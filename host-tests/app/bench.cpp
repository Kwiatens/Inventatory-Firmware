// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "bench.h"

#include "BLEDevice.h"
#include "Preferences.h"
#include "U8g2lib.h"
#include "WiFi.h"
#include "config/config.h"
#include "config/hardware.h"
#include "esp_partition.h"
#include "host_board.h"
#include "host_firmware_slots.h"
#include "host_freertos.h"
#include "hostnet.h"
#include "setup/setup_state_store.h"
#include "storage/outbox_store.h"

#include "../../test/firmware_package_vectors.h"

#include <sys/time.h>

#include <algorithm>
#include <cstdlib>
#include <utility>

using namespace inventatory_scan;
using host_tasks::ChipStop;

namespace {

unsigned long long clockAtBootMs = 0;

std::pair<int, int> contactOf(char key) {
  static const std::string rows[4] = {"123A", "456B", "789C", "*0#D"};
  static const int rowPins[4] = {KEYPAD_ROW_1_PIN, KEYPAD_ROW_2_PIN, KEYPAD_ROW_3_PIN, KEYPAD_ROW_4_PIN};
  static const int columnPins[4] = {KEYPAD_COLUMN_1_PIN, KEYPAD_COLUMN_2_PIN, KEYPAD_COLUMN_3_PIN,
                                    KEYPAD_COLUMN_4_PIN};
  for (int row = 0; row < 4; ++row) {
    const auto column = rows[row].find(key);
    if (column != std::string::npos) return {columnPins[column], rowPins[row]};
  }
  std::abort();
}

// No pin is held any more.
void freePins() {
  auto& board = hostBoard();
  std::fill(std::begin(board.held), std::end(board.held), false);
  board.releasePins();
}

// Reads the queue with the firmware's own class.
template <typename Read>
void readQueue(Read read) {
  host_nvs::asAfterRestart([&] {
    OutboxStore queue;
    if (!queue.begin("inv_outbox", Bench::kDeviceId) || !queue.load()) return;
    DeviceEventRecord scan;
    for (std::size_t index = 0; queue.peek(index, scan); ++index) read(scan);
  });
}

}  // namespace

long long benchClockUs() { return static_cast<long long>(clockAtBootMs + host_tasks::uptime()) * 1000LL; }

// The firmware library calls this instead of gettimeofday(); see the Makefile.
extern "C" int host_gettimeofday(timeval* time, void*) noexcept {
  time->tv_sec = static_cast<time_t>(benchClockUs() / 1000000LL);
  time->tv_usec = static_cast<suseconds_t>(benchClockUs() % 1000000LL);
  return 0;
}

Bench::Bench() : pc(kToken) {
  host_nvs::reset();
  resetHostNetwork();
  WiFi.disconnect(true);
  resetHostFirmwareSlots();
  resetHostBluetooth();
  hostRtosFaults() = {};
  hostPartitionTable() = {};
  hostBoard().scanner = {};
  hostBoard().contacts.clear();
  hostBoard().wakePins = 0;
  freePins();
  hostBoard().clearLog();
  hostSeedRandom(1);
  clockAtBootMs = 0;
  batteryMillivolts(4000);
  charger(false, false);
  hostNetwork().answerAfterMs = 40;
  hostNetwork().mdnsTakesMs = 3000;
  hostNetwork().responder = [this](const std::string& request) { return pc.answer(request); };

  SetupStateStore setup;
  ProvisionedSettings settings;
  settings.wifiSsid = hostNetwork().ssid.c_str();
  settings.wifiPassword = hostNetwork().password.c_str();
  settings.deviceToken = kToken;
  if (!setup.begin() || !setup.save(settings)) std::abort();
  host_nvs::reboot();
}

Bench::~Bench() { stop(); }

void Bench::powerOn() {
  hostBoard().adcInReset = false;
  hostSetResetReason(ESP_RST_POWERON);
  boot(false);
}

void Bench::powerOnAndConnect() {
  powerOn();
  const int before = pc.requests();
  runUntil([&] { return pc.requests() > before; }, 10000);
  // The scanner module can take up to 2 s after its power came.
  run(1000);
  forgetScreens();
}

void Bench::cutPower() {
  stop();
  // The module and the pins lose their power too.
  hostBoard().scanner.losePower();
  freePins();
  lastStop_ = ChipStop::PowerCut;
}

void Bench::stop() {
  clockAtBootMs += host_tasks::uptime();
  host_tasks::reset();
  later_.clear();
  image_.unload();
  freeHostSemaphores();
  resetHostBluetooth();
  hostBoard().releasePins();
  hostBoard().scanner.closePort();
  WiFi.disconnect(true);
}

void Bench::later(unsigned long ms, std::function<void()> action) {
  later_.emplace_back(ms, std::move(action));
  host_tasks::start(
      [](void* context) {
        const auto& [delayMs, act] = *static_cast<decltype(later_)::value_type*>(context);
        host_tasks::sleep(delayMs);
        act();
      },
      &later_.back());
}

void Bench::boot(bool keepRtcMemory) {
  ++boots_;
  hostBoard().cpuMhz = 240;
  hostFirmwareSlots().boot();
  host_nvs::closePartitions();
  hostBoard().scanner.chipStarted(!hostBoard().held[GM65_TX_PIN]);
  image_.load(keepRtcMemory);
  forgetScreens();
  // What the ROM and the Arduino core need before our code runs.
  delay(300);
  step([&] { image_.setup(); });
}

template <typename Step>
void Bench::step(Step step) {
  try {
    step();
  } catch (const ChipStop& why) {
    chipStopped(why);
  }
}

void Bench::chipStopped(ChipStop why) {
  stop();
  lastStop_ = why;
  if (why == ChipStop::PowerCut) hostBoard().scanner.losePower();
  if (why != ChipStop::DeepSleep) freePins();
  if (why == ChipStop::Restart || why == ChipStop::Rollback) {
    hostSetResetReason(ESP_RST_SW);
    boot(true);
  }
}

void Bench::run(unsigned long ms) {
  const auto until = benchClockUs() + static_cast<long long>(ms) * 1000LL;
  while (benchClockUs() < until) {
    if (isOn()) {
      step([&] { image_.loop(); });
    } else {
      // Off or in deep sleep: only the wall clock runs.
      clockAtBootMs += static_cast<unsigned long long>((until - benchClockUs()) / 1000LL);
    }
  }
}

void Bench::keepInView(const std::string& label, HostScannerModule::Label kind, unsigned long ms) {
  constexpr unsigned long kReadIntervalMs = 500;
  const auto see = [&] { hostBoard().scanner.see(label, kind, static_cast<unsigned long long>(benchClockUs()) / 1000ULL); };
  see();
  run(kStepMs);
  for (unsigned long passed = kReadIntervalMs; passed <= ms; passed += kReadIntervalMs) {
    run(kReadIntervalMs);
    see();
  }
  if (ms > 0) run(kStepMs);
}

void Bench::sendFromModule(const std::string& bytes) {
  hostBoard().scanner.send(bytes);
  run(kStepMs);
}

void Bench::hold(const std::string& keys, unsigned long ms) {
  auto& contacts = hostBoard().contacts;
  if (!isOn()) {
    // Deep sleep ends with '*', and the chip starts over. The start takes longer than a press.
    if (lastStop_ != ChipStop::DeepSleep || keys.find('*') == std::string::npos) return;
    if ((std::exchange(hostBoard().wakePins, 0) >> contactOf('*').first & 1U) == 0U) return;
    contacts[contactOf('*')] = kShortPressMs;
    hostSetResetReason(ESP_RST_DEEPSLEEP);
    boot(true);
    return;
  }
  for (const char key : keys) contacts[contactOf(key)] = host_tasks::uptime() + ms;
  run(ms + kShortPressMs);
  contacts.clear();
}

void Bench::holdAnd(char held, unsigned long ms, unsigned long afterMs, const std::function<void()>& action) {
  hostBoard().contacts[contactOf(held)] = host_tasks::uptime() + ms;
  run(afterMs);
  action();
  run(ms - afterMs + kShortPressMs);
  hostBoard().contacts.clear();
}

void Bench::holdAndPress(char held, unsigned long ms, char pressed, unsigned long afterMs) {
  holdAnd(held, ms, afterMs, [&] { hostBoard().contacts[contactOf(pressed)] = host_tasks::uptime() + kShortPressMs; });
}

void Bench::scanAndPress(const std::string& label, const std::string& keys) {
  scan(label);
  for (const char key : keys) press(key);
}

bool Bench::shows(const std::string& text) const { return screen().find(text) != std::string::npos; }

bool Bench::everShowed(const std::string& text) const {
  const auto& history = hostPanel().history;
  return std::any_of(history.begin(), history.end(),
                     [&](const std::string& screen) { return screen.find(text) != std::string::npos; });
}

void Bench::forgetScreens() { hostPanel().clearHistory(); }
std::string Bench::screen() const { return hostPanel().powerSave ? std::string() : hostPanel().text; }

std::string Bench::queue() const {
  std::string text;
  readQueue([&](const DeviceEventRecord& scan) {
    text += (text.empty() ? "" : " ") + std::string(scan.code.c_str()) + (scan.value > 0 ? ":+" : ":") +
            std::to_string(scan.value);
  });
  return text;
}

std::size_t Bench::queued() const { return queuedIds().size(); }

std::vector<std::string> Bench::queuedIds() const {
  std::vector<std::string> ids;
  readQueue([&](const DeviceEventRecord& scan) { ids.emplace_back(scan.eventId.c_str()); });
  return ids;
}

void Bench::unpair() { host_nvs::storage().erase("inv_setup"); }

bool Bench::pairFromPc(const std::string& token) {
  pc.pairWith(token);
  const auto& net = hostNetwork();
  if (!shows(std::to_string(hostBluetooth().passkey)) || !hostBluetooth().pair(hostBluetooth().passkey)) return false;
  std::string request = {1, static_cast<char>(net.ssid.size()), static_cast<char>(net.password.size()),
                         static_cast<char>(token.size())};
  hostBluetooth().sendRequest(request + net.ssid + net.password + token);
  return true;
}

void Bench::offerUpdate() {
  using namespace firmware_vectors;
  std::string image;
  for (uint32_t index = 0; index < kVectorImageSize; ++index) image += static_cast<char>(index * 31U + 7U);
  pc.serveFirmware(std::string(reinterpret_cast<const char*>(kVectorValid), sizeof(kVectorValid)), image);
}

void Bench::openUpdate() {
  hold("*D", 2000);
  runUntil([&] { return shows("Install update?"); }, 10000);
}

void Bench::wifi(bool up) { hostNetwork().accessPointUp = up; }

void Bench::pcRunning(bool running) {
  hostNetwork().connectSucceeds = running;
  hostNetwork().mdnsFindsServer = running;
}

void Bench::batteryMillivolts(unsigned millivolts) {
  // Undoes the divider and the correction of BatteryMonitor::readMillivolts().
  const auto cell = static_cast<unsigned long long>(millivolts) * 1000000ULL / hardware::kBatteryReadingScalePpm;
  hostBoard().pinMillivolts[BATTERY_ADC_PIN] = static_cast<uint32_t>(
      cell * BATTERY_DIVIDER_BOTTOM_OHMS / (BATTERY_DIVIDER_TOP_OHMS + BATTERY_DIVIDER_BOTTOM_OHMS));
}

void Bench::charger(bool plugged, bool charging) {
  constexpr uint32_t kHighMillivolts = 2300;
  hostBoard().pinMillivolts[hardware::kConnectorSensePin] = plugged ? kHighMillivolts : 0;
  hostBoard().pinMillivolts[hardware::kChargingLedPin] = charging ? kHighMillivolts : 0;
}
