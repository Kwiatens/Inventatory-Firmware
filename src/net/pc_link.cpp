// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "net/pc_link.h"

#include "config/config.h"
#include "log/device_log.h"

#include <WiFi.h>
#include <esp_wifi.h>

#include <utility>

namespace inventatory_scan {

namespace {

constexpr unsigned long kStartTimeoutMs = 1000UL;
constexpr uint32_t kTaskStackBytes = 8192;
constexpr unsigned long kTaskIntervalMs = 10;
constexpr unsigned long kJoinIntervalInPauseMs = 2000UL;

// Where the search for the Wi-Fi starts, because looking through all channels takes 2 s. 0 is unknown.
RTC_DATA_ATTR int32_t rtcWifiChannel = 0;

// Waits for done() for up to kStartTimeoutMs; true if it became true in time.
template <typename Done>
bool waitFor(Done done) {
  const unsigned long deadline = millis() + kStartTimeoutMs;
  while (!done() && static_cast<long>(deadline - millis()) > 0) delay(1);
  return done();
}

}  // namespace

void PcLink::begin(const String& deviceId) {
  // Before any WiFi.mode(): the driver picks flash or RAM storage once, at its first start, and in flash it keeps its
  // own copy of the SSID, password and PMK.
  WiFi.persistent(false);
  setDeviceId(deviceId);
}

bool PcLink::start() {
  if (task_ == Task::None) {
    prepareConfig();
    if (!createTask()) return false;
  }
  waitFor([this] { return task_ != Task::Starting; });
  if (task_ != Task::Running) return false;

  if (!pauseRequested_) return true;
  if (!waitFor([this] { return paused_.load(); })) return false;
  prepareConfig();
  resume();
  // Then it has read the new pairing.
  return waitFor([this] { return !paused_; });
}

// Only while the task rests or before there is one, because it reads config_ on the other core.
void PcLink::prepareConfig() {
  config_.token = pairing_.deviceToken;
  config_.transportCounterStore = &requestNumbers_;
  config_.fallbackHost = FALLBACK_HOST;
  config_.fallbackPort = FALLBACK_PORT;
}

bool PcLink::createTask() {
  wifiOn_ = false;
  paused_ = false;
  wifiOffInPause_ = false;
  pauseRequested_ = false;
  lastJoinAt_ = 0;
  // First the state, because the task may be faster than the next line.
  task_ = Task::Starting;
  const auto created = xTaskCreatePinnedToCore(taskEntry, "inventatory-net", kTaskStackBytes, this, 1, nullptr, 0);
  if (created == pdPASS) return true;
  deviceLog.println("Network worker: task allocation failed");
  task_ = Task::None;
  return false;
}

bool PcLink::send(const String& requestId, const String& payload) {
  if (task_ != Task::Running || requestOpen()) return false;
  answer_ = Answer{};
  answer_.requestId = requestId;
  payload_ = payload;
  exchange_ = Exchange::Waiting;
  return true;
}

bool PcLink::takeAnswer(Answer& answer) {
  if (exchange_ != Exchange::Answered) return false;
  answer = std::move(answer_);
  exchange_ = Exchange::Free;
  return true;
}

void PcLink::requestPause(WifiInPause wifi) {
  wifiOffInPause_ = wifi == WifiInPause::Off;
  // One left from an earlier pause must not answer for this one, so it goes first.
  paused_ = false;
  pauseRequested_ = true;
}

bool PcLink::pauseAndWait(unsigned long timeoutMs) {
  const bool wasRequested = pauseRequested_.load();
  const bool wasWifiOff = wifiOffInPause_.load();
  requestPause(WifiInPause::Off);

  const auto deadline = millis() + timeoutMs;
  while (task_ != Task::None && !paused_ && static_cast<long>(deadline - millis()) > 0) delay(1);
  if (task_ != Task::None && !paused_) {
    wifiOffInPause_ = wasWifiOff;
    pauseRequested_ = wasRequested;
    return false;
  }
  return true;
}

void PcLink::resume() {
  wifiOffInPause_ = false;
  lastJoinAt_ = 0;
  pauseRequested_ = false;
}

bool PcLink::postFirmware(const char* path, const String& body, int& status, String& response) {
  if (!paused()) return false;
  return client_.postFirmware(path, body, status, response);
}

bool PcLink::keepWifiInPause() {
  if (WiFi.isConnected()) return true;
  if (WiFi.getMode() != WIFI_STA) {
    WiFi.mode(WIFI_STA);
    delay(50);
  }
  if (millis() - lastJoinAt_ < kJoinIntervalInPauseMs) return false;
  deviceLog.println("Connecting for OTA to saved local Wi-Fi.");
  joinWifi();
  return false;
}

bool PcLink::wifiConnected() const { return WiFi.isConnected(); }
int PcLink::wifiSignal() const { return WiFi.RSSI(); }

void PcLink::tryPairing(const ProvisionedSettings& pairing) {
  setPairing(pairing);
  joinWifi();
}

void PcLink::leaveWifi() { WiFi.disconnect(false); }

void PcLink::joinWifi() {
  lastJoinAt_ = millis();
  WiFi.mode(WIFI_STA);
  // With the default of 40 MHz an R1 next to the router lost 4 of 10 packets. With 20 MHz it lost none.
  if (esp_wifi_set_bandwidth(WIFI_IF_STA, WIFI_BW_HT20) != ESP_OK) deviceLog.println("Wi-Fi stays on a wide channel");
  WiFi.begin(pairing_.wifiSsid.c_str(), pairing_.wifiPassword.c_str(), rtcWifiChannel);
}

// From here on, everything runs in the task on core 0.

void PcLink::taskEntry(void* context) { static_cast<PcLink*>(context)->run(); }

void PcLink::run() {
  if (!client_.begin(config_)) {
    deviceLog.println("Network worker: client initialization failed");
    task_ = Task::None;
    vTaskDelete(nullptr);
    return;
  }
  wifiOn_ = true;
  task_ = Task::Running;
  // Core 1 can end one pause and ask for the next between two looks, so paused_ does not say what this task did.
  bool resting = false;
  for (;;) {
    if (pauseRequested_) {
      if (!paused_) rest();
      resting = true;
    } else {
      if (resting) goOn();
      resting = false;
      keepWifiJoined();
      serveRequest();
    }
    vTaskDelay(pdMS_TO_TICKS(kTaskIntervalMs));
  }
}

void PcLink::rest() {
  client_.end();
  if (wifiOffInPause_) {
    WiFi.disconnect(true);
    WiFi.mode(WIFI_OFF);
    wifiOn_ = false;
  }
  paused_ = true;
}

void PcLink::goOn() {
  client_.begin(config_);
  wifiOn_ = true;
  lastJoinAt_ = 0;
  wifiWasConnected_ = false;
  paused_ = false;
}

void PcLink::keepWifiJoined() {
  const bool connected = WiFi.isConnected();
  if (connected && !wifiWasConnected_) {
    wifiJoined_ = true;
    rtcWifiChannel = WiFi.channel();
    // Keep provisioning details off the serial console.
    deviceLog.println("Local Wi-Fi connected");
  }
  wifiWasConnected_ = connected;
  if (connected || (lastJoinAt_ != 0 && millis() - lastJoinAt_ < WIFI_RECONNECT_INTERVAL_MS)) return;
  deviceLog.println("Reconnecting to saved local Wi-Fi.");
  joinWifi();
}

void PcLink::serveRequest() {
  if (exchange_ != Exchange::Waiting) return;
  answer_.received = WiFi.isConnected() && client_.postSync(payload_, answer_.status, answer_.body);
  if (!answer_.received) {
    // Logged here because only the client knows why the exchange failed.
    deviceLog.print("Sync: no authenticated answer, ");
    deviceLog.println(WiFi.isConnected() ? client_.lastFailure() : "Wi-Fi down");
  }
  exchange_ = Exchange::Answered;
}

}  // namespace inventatory_scan
