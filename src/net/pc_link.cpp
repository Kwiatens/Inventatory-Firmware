// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "net/pc_link.h"

#include "config/config.h"
#include "log/device_log.h"

#include <WiFi.h>

namespace inventatory_scan {

namespace {

constexpr unsigned long kStartTimeoutMs = 1000UL;
constexpr uint32_t kTaskStackBytes = 8192;
constexpr unsigned long kTaskIntervalMs = 10;
constexpr unsigned long kJoinIntervalInPauseMs = 2000UL;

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
  config_.token = pairing_.deviceToken;
  config_.transportCounterStore = &requestNumbers_;
  config_.fallbackHost = FALLBACK_HOST;
  config_.fallbackPort = FALLBACK_PORT;
  if (task_.load() == nullptr && !createTask()) return false;

  const auto taskGone = [this]() { return task_.load() == nullptr; };
  waitFor([&]() { return taskGone() || clientTried_.load(); });
  if (!clientTried_ || !clientReady_ || taskGone()) return false;

  waitFor([&]() { return taskGone() || running_.load(); });
  if (!running_ || taskGone()) return false;

  if (pauseRequested_) {
    waitFor([&]() { return taskGone() || paused_.load(); });
    if (!taskGone() && !paused_) return false;

    resume();
    waitFor([&]() { return taskGone() || !paused_.load(); });
    if (taskGone() || paused_) return false;
  }
  return true;
}

bool PcLink::createTask() {
  clientTried_ = false;
  clientReady_ = false;
  running_ = false;
  wifiOn_ = false;
  paused_ = false;
  wifiOffInPause_ = false;
  pauseRequested_ = false;
  lastJoinAt_ = 0;
  // Core 1 may read the handle at any time, so it is kept once a task exists.
  if (mutex_.load() == nullptr) {
    mutex_ = xSemaphoreCreateMutex();
    if (mutex_.load() == nullptr) {
      deviceLog.println("Network worker: mutex allocation failed");
      return false;
    }
  }

  taskReleased_ = false;
  TaskHandle_t created = nullptr;
  if (xTaskCreatePinnedToCore(taskEntry, "inventatory-net", kTaskStackBytes, this, 1, &created, 0) != pdPASS) {
    // Core 1 creates the task and none is running, so this is safe here.
    deviceLog.println("Network worker: task allocation failed");
    vSemaphoreDelete(mutex_.load());
    mutex_ = nullptr;
    return false;
  }

  // The task waits on this flag so an early failure cannot race handle publication.
  task_ = created;
  taskReleased_ = true;
  return true;
}

bool PcLink::send(const String& requestId, const String& payload) {
  if (!running_ || mutex_ == nullptr || xSemaphoreTake(mutex_, pdMS_TO_TICKS(5)) != pdTRUE) return false;
  const bool available = !requestWaiting_ && !answerWaiting_;
  if (available) {
    requestId_ = requestId;
    requestPayload_ = payload;
    requestWaiting_ = true;
    requestOpen_ = true;
  }
  xSemaphoreGive(mutex_);
  return available;
}

bool PcLink::takeAnswer(Answer& answer) {
  if (mutex_ == nullptr || xSemaphoreTake(mutex_, 0) != pdTRUE) return false;
  const bool there = answerWaiting_;
  if (there) {
    answer = answer_;
    answerWaiting_ = false;
    answer_.body.clear();
    requestOpen_ = false;
  }
  xSemaphoreGive(mutex_);
  return there;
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
  while (task_.load() != nullptr && !paused_ && static_cast<long>(deadline - millis()) > 0) delay(1);
  if (task_.load() != nullptr && !paused_) {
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

void PcLink::setWifiPowerSave(bool on) { WiFi.setSleep(on); }
bool PcLink::wifiConnected() const { return WiFi.isConnected(); }
int PcLink::wifiSignal() const { return WiFi.RSSI(); }

void PcLink::tryPairing(const ProvisionedSettings& pairing) {
  setPairing(pairing);
  WiFi.mode(WIFI_STA);
  joinWifi();
}

void PcLink::leaveWifi() { WiFi.disconnect(false); }

void PcLink::joinWifi() {
  lastJoinAt_ = millis();
  WiFi.begin(pairing_.wifiSsid.c_str(), pairing_.wifiPassword.c_str());
}

// From here on, everything runs in the task on core 0.

void PcLink::taskEntry(void* context) { static_cast<PcLink*>(context)->run(); }

void PcLink::run() {
  while (!taskReleased_.load()) vTaskDelay(pdMS_TO_TICKS(1));

  const bool ready = client_.begin(config_);
  clientReady_ = ready;
  clientTried_ = true;
  if (!ready) {
    deviceLog.println("Network worker: client initialization failed");
    running_ = false;
    task_ = nullptr;
    vTaskDelete(nullptr);
    return;
  }
  wifiOn_ = true;
  running_ = true;
  for (;;) {
    if (pauseRequested_) {
      if (!paused_) rest();
    } else {
      if (paused_) goOn();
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
  paused_ = false;
  client_.begin(config_);
  wifiOn_ = true;
  lastJoinAt_ = 0;
  wifiWasConnected_ = false;
}

void PcLink::keepWifiJoined() {
  const bool connected = WiFi.isConnected();
  if (connected && !wifiWasConnected_) {
    wifiJoined_ = true;
    // Keep provisioning details off the serial console.
    deviceLog.println("Local Wi-Fi connected");
  }
  wifiWasConnected_ = connected;
  if (connected || (lastJoinAt_ != 0 && millis() - lastJoinAt_ < WIFI_RECONNECT_INTERVAL_MS)) return;
  deviceLog.println("Reconnecting to saved local Wi-Fi.");
  joinWifi();
}

void PcLink::serveRequest() {
  String requestId;
  String payload;
  if (xSemaphoreTake(mutex_, pdMS_TO_TICKS(10)) != pdTRUE) return;
  const bool waiting = requestWaiting_;
  if (waiting) {
    requestId = requestId_;
    payload = requestPayload_;
    requestWaiting_ = false;
    requestId_.clear();
    requestPayload_.clear();
  }
  xSemaphoreGive(mutex_);
  if (!waiting) return;

  int status = 0;
  String body;
  const bool received = WiFi.isConnected() && client_.postSync(payload, status, body);
  if (!received) {
    // Logged here because only the client knows why the exchange failed.
    deviceLog.print("Sync: no authenticated answer, ");
    deviceLog.println(WiFi.isConnected() ? client_.lastFailure() : "Wi-Fi down");
  }
  if (xSemaphoreTake(mutex_, portMAX_DELAY) != pdTRUE) return;
  answer_.requestId = requestId;
  answer_.received = received;
  answer_.status = status;
  answer_.body = body;
  answerWaiting_ = true;
  xSemaphoreGive(mutex_);
}

}  // namespace inventatory_scan
