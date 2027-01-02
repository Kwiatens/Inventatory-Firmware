// Inventatory Scan R1
// The bench build: the normal firmware with a test link over USB. Never part of a release.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "bench_hands.h"
#include "bench_link.h"
#include "bench_meter.h"
#include "bench_screen.h"

#include "app/inventatory_scan_app.h"
#include "config/version.h"

#include <Arduino.h>
#include <Preferences.h>
#include <WiFi.h>
#include <esp_heap_caps.h>
#include <esp_sleep.h>
#include <esp_system.h>
#include <mdns.h>
#include <soc/sens_struct.h>

#include <cstdlib>
#include <cstring>

namespace bench {

namespace {

constexpr uint32_t kStackBytes = 6144;
constexpr std::size_t kUsbSendBytes = 4096;
constexpr std::size_t kUsbReceiveBytes = 2300;
constexpr std::size_t kEventsPerAnswer = 40;
// A test inventory announces itself under this name, so the scanner never finds the real one.
constexpr char kServiceName[] = "_inventatory-bench";

// What the link takes from the heap. The normal firmware has this much more.
std::size_t gHeapUsed = 0;

// The app draws the first number of a new queue at this moment too, before the radio makes it really random.
uint32_t gRandomAtStart = 0;

// Survives a reset, and holds nonsense after the power was away.
struct WrongChannel {
  uint32_t known;
  int32_t channel;
};
constexpr uint32_t kChannelKnown = 0x57C0A11E;
RTC_NOINIT_ATTR WrongChannel gNextWrongChannel;
// Says that the next start leaves the battery reading stuck and starts once more.
constexpr uint32_t kStickReading = 0x57C4ADC0;
RTC_NOINIT_ATTR uint32_t gStickReading;
// The channel that Wi-Fi is told until the next start. 0 leaves it alone.
int32_t gWrongChannel = 0;

Link gLink;
char gText[2100];

void hexOf(const uint8_t* bytes, std::size_t length, char* text) {
  for (std::size_t i = 0; i < length; ++i) snprintf(text + 2 * i, 3, "%02x", bytes[i]);
  text[2 * length] = '\0';
}

// Reads hex up to a space or the end. Returns how many bytes it wrote, or -1.
int bytesOf(const char* hex, uint8_t* bytes, std::size_t limit) {
  std::size_t length = 0;
  while (hex[0] != '\0' && hex[0] != ' ') {
    const char pair[3] = {hex[0], hex[1], '\0'};
    char* end = nullptr;
    const auto value = static_cast<uint8_t>(std::strtoul(pair, &end, 16));
    if (end != pair + 2 || length == limit) return -1;
    bytes[length++] = value;
    hex += 2;
  }
  return static_cast<int>(length);
}

String textOf(const char* hex) {
  uint8_t bytes[65] = {};
  return bytesOf(hex, bytes, sizeof(bytes) - 1) < 0 ? String() : String(reinterpret_cast<const char*>(bytes));
}

const char* nextArgument(const char* arguments) {
  const char* space = std::strchr(arguments, ' ');
  return space == nullptr ? "" : space + 1;
}

uint32_t stackLeft(const char* task) {
  const TaskHandle_t handle = xTaskGetHandle(task);
  return handle == nullptr ? 0 : uxTaskGetStackHighWaterMark(handle);
}

bool describeMemory() {
  snprintf(gText, sizeof(gText), "free=%u lowest=%u largest=%u bench=%u stack.app=%u stack.net=%u",
           static_cast<unsigned>(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           static_cast<unsigned>(heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           static_cast<unsigned>(heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT)),
           static_cast<unsigned>(gHeapUsed), static_cast<unsigned>(stackLeft("loopTask")),
           static_cast<unsigned>(stackLeft("inventatory-net")));
  return true;
}

bool describeTotals() {
  std::size_t used = 0;
  for (std::size_t i = 0; i < static_cast<std::size_t>(Probe::Count); ++i) {
    const Total sum = total(static_cast<Probe>(i));
    used += snprintf(gText + used, sizeof(gText) - used, "%s%u,%llu,%u", i == 0 ? "" : " ",
                     static_cast<unsigned>(sum.count), static_cast<unsigned long long>(sum.sumUs),
                     static_cast<unsigned>(sum.longestUs));
  }
  return true;
}

bool describeEvents() {
  std::size_t used = snprintf(gText, sizeof(gText), "%u", static_cast<unsigned>(lostEvents()));
  Event event;
  for (std::size_t i = 0; i < kEventsPerAnswer && takeEvent(event); ++i) {
    used += snprintf(gText + used, sizeof(gText) - used, " %u,%u,%u,%u", static_cast<unsigned>(event.probe),
                     static_cast<unsigned>(event.startedUs), static_cast<unsigned>(event.tookUs),
                     static_cast<unsigned>(event.detail));
  }
  return true;
}

// The scanner restarts after it, and starts paired.
bool pair(const char* arguments) {
  inventatory_scan::ProvisionedSettings settings;
  settings.wifiSsid = textOf(arguments);
  arguments = nextArgument(arguments);
  settings.wifiPassword = textOf(arguments);
  settings.deviceToken = nextArgument(arguments);
  inventatory_scan::SetupStateStore store;
  return store.begin() && store.save(settings);
}

// Fills gText with the answer. False when the command is unknown or could not be done.
bool run(const Command& command) {
  const auto is = [&](const char* name) { return std::strcmp(command.name, name) == 0; };
  const char* arguments = command.arguments;
  gText[0] = '\0';
  if (is("hello")) {
    snprintf(gText, sizeof(gText), "firmware=%s uptime=%lu reset=%d wifi=%d mhz=%lu random=%lu",
             inventatory_scan::kFirmwareVersion, millis(), static_cast<int>(esp_reset_reason()),
             WiFi.isConnected() ? 1 : 0, static_cast<unsigned long>(getCpuFrequencyMhz()),
             static_cast<unsigned long>(gRandomAtStart));
    return true;
  }
  if (is("label")) {
    static uint8_t bytes[1030];
    const int length = bytesOf(arguments, bytes, sizeof(bytes));
    return length > 0 && sendLabel(bytes, static_cast<std::size_t>(length));
  }
  if (is("tomodule")) {
    static uint8_t bytes[1030];
    const uint32_t baud = std::strtoul(arguments, nullptr, 10);
    const int length = bytesOf(nextArgument(arguments), bytes, sizeof(bytes));
    if (length <= 0 || baud == 0) return false;
    sendToModule(bytes, static_cast<std::size_t>(length), baud);
    return true;
  }
  if (is("frommodule")) {
    static uint8_t bytes[512];
    hexOf(bytes, heardFromModule(bytes, sizeof(bytes)), gText);
    return true;
  }
  if (is("modulepower")) {
    snprintf(gText, sizeof(gText), "%d", moduleHasPower() ? 1 : 0);
    return true;
  }
  if (is("keys")) {
    char keys[17] = {};
    unsigned long ms = 0;
    return sscanf(arguments, "%16s %lu", keys, &ms) == 2 && holdKeys(keys, ms);
  }
  if (is("text")) {
    static char text[kScreenTextBytes];
    copyScreenText(text);
    hexOf(reinterpret_cast<const uint8_t*>(text), std::strlen(text), gText);
    return true;
  }
  if (is("picture")) {
    static uint8_t picture[kPictureBytes];
    copyPicture(picture);
    hexOf(picture, sizeof(picture), gText);
    return true;
  }
  if (is("memory")) return describeMemory();
  if (is("totals")) return describeTotals();
  if (is("events")) return describeEvents();
  if (is("clear")) {
    clearMeter();
    return true;
  }
  if (is("millivolts")) {
    int pin = 0;
    int millivolts = 0;
    return sscanf(arguments, "%d %d", &pin, &millivolts) == 2 && setMillivolts(pin, millivolts);
  }
  if (is("dropwifi")) return WiFi.disconnect();
  if (is("wrongchannel")) {
    gNextWrongChannel = {kChannelKnown, static_cast<int32_t>(std::strtol(arguments, nullptr, 10))};
    return gNextWrongChannel.channel >= 1 && gNextWrongChannel.channel <= 13;
  }
  if (is("wakeafter")) {
    const uint64_t ms = std::strtoul(arguments, nullptr, 10);
    return ms > 0 && esp_sleep_enable_timer_wakeup(ms * 1000) == ESP_OK;
  }
  if (is("pair")) return pair(arguments);
  return is("restart") || is("crash") || is("stickreading");
}

void serve(void*) {
  Command command;
  char lastId[12] = "";
  bool done = false;
  for (;;) {
    while (gLink.receive(command)) {
      // The PC repeats a command when the answer got lost. It must not scan the label twice.
      if (std::strcmp(command.id, lastId) != 0) {
        done = run(command);
        strlcpy(lastId, command.id, sizeof(lastId));
      }
      gLink.reply(command.id, done, gText);
      const bool stick = std::strcmp(command.name, "stickreading") == 0;
      if (stick || std::strcmp(command.name, "restart") == 0) {
        if (stick) gStickReading = kStickReading;
        Serial.flush();
        ESP.restart();
      }
      if (std::strcmp(command.name, "crash") == 0) abort();
    }
    vTaskDelay(pdMS_TO_TICKS(2));
  }
}

void start() {
  // Above the app and next to it, so a command is answered while the app waits for something.
  const std::size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  xTaskCreatePinnedToCore(serve, "bench", kStackBytes, nullptr, 2, nullptr, 1);
  gHeapUsed += before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

}  // namespace

}  // namespace bench

using bench::Probe;
using inventatory_scan::InventatoryClient;
using inventatory_scan::InventatoryScanApp;
using inventatory_scan::SetupStateStore;

// The linker sends every call of X in the firmware to __wrap_X, and __real_X is the original (platformio.ini).
extern "C" {

// Runs before Serial.begin(), which keeps buffers that are already there.
void initVariant() {
  if (bench::gStickReading == bench::kStickReading) {
    bench::gStickReading = 0;
    // What a reset leaves behind when it hits the chip between two readings of the battery.
    SENS.sar_peri_reset_conf.saradc_reset = 1;
    esp_restart();
  }
  const std::size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
  Serial.setTxBufferSize(bench::kUsbSendBytes);
  Serial.setRxBufferSize(bench::kUsbReceiveBytes);
  bench::gHeapUsed = before - heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void __real__ZN16inventatory_scan18InventatoryScanApp5beginEv(InventatoryScanApp* app);
void __wrap__ZN16inventatory_scan18InventatoryScanApp5beginEv(InventatoryScanApp* app) {
  bench::gRandomAtStart = esp_random();
  if (bench::gNextWrongChannel.known == bench::kChannelKnown) bench::gWrongChannel = bench::gNextWrongChannel.channel;
  bench::gNextWrongChannel.known = 0;
  bench::start();
  __real__ZN16inventatory_scan18InventatoryScanApp5beginEv(app);
}

void __real__ZN16inventatory_scan18InventatoryScanApp4loopEv(InventatoryScanApp* app);
void __wrap__ZN16inventatory_scan18InventatoryScanApp4loopEv(InventatoryScanApp* app) {
  const uint32_t started = bench::nowUs();
  __real__ZN16inventatory_scan18InventatoryScanApp4loopEv(app);
  bench::note(Probe::Loop, started, bench::nowUs() - started);
}

bool __real__ZN16inventatory_scan17InventatoryClient8postSyncERK6StringRiRS1_(InventatoryClient* client,
                                                                             const String& payload, int& status,
                                                                             String& body);
bool __wrap__ZN16inventatory_scan17InventatoryClient8postSyncERK6StringRiRS1_(InventatoryClient* client,
                                                                             const String& payload, int& status,
                                                                             String& body) {
  const uint32_t started = bench::nowUs();
  const bool answered =
      __real__ZN16inventatory_scan17InventatoryClient8postSyncERK6StringRiRS1_(client, payload, status, body);
  bench::note(Probe::Request, started, bench::nowUs() - started, answered ? 1 : 0);
  return answered;
}

wl_status_t __real__ZN12WiFiSTAClass5beginEPKcS1_iPKhb(WiFiSTAClass* wifi, const char* ssid, const char* password,
                                                       int32_t channel, const uint8_t* bssid, bool connect);
wl_status_t __wrap__ZN12WiFiSTAClass5beginEPKcS1_iPKhb(WiFiSTAClass* wifi, const char* ssid, const char* password,
                                                       int32_t channel, const uint8_t* bssid, bool connect) {
  if (bench::gWrongChannel != 0) channel = bench::gWrongChannel;
  return __real__ZN12WiFiSTAClass5beginEPKcS1_iPKhb(wifi, ssid, password, channel, bssid, connect);
}

int __real__ZN10WiFiClient7connectE9IPAddressti(WiFiClient* client, IPAddress ip, uint16_t port, int32_t timeoutMs);
int __wrap__ZN10WiFiClient7connectE9IPAddressti(WiFiClient* client, IPAddress ip, uint16_t port, int32_t timeoutMs) {
  const uint32_t started = bench::nowUs();
  const int connected = __real__ZN10WiFiClient7connectE9IPAddressti(client, ip, port, timeoutMs);
  bench::note(Probe::Connect, started, bench::nowUs() - started, connected != 0 ? 1 : 0);
  return connected;
}

esp_err_t __real_mdns_query_ptr(const char* service, const char* protocol, uint32_t timeout, size_t most,
                                mdns_result_t** results);
esp_err_t __wrap_mdns_query_ptr(const char* service, const char* protocol, uint32_t timeout, size_t most,
                                mdns_result_t** results) {
  const uint32_t started = bench::nowUs();
  const bool right = strcmp(service, "_inventatory") == 0;
  const esp_err_t error = __real_mdns_query_ptr(right ? bench::kServiceName : service, protocol, timeout, most, results);
  uint16_t found = 0;
  for (const mdns_result_t* result = *results; result != nullptr; result = result->next) ++found;
  bench::note(Probe::Discovery, started, bench::nowUs() - started, found);
  return error;
}

bool __real__ZN16inventatory_scan15SetupStateStore23reserveTransportCounterERy(SetupStateStore* store,
                                                                              uint64_t& counter);
bool __wrap__ZN16inventatory_scan15SetupStateStore23reserveTransportCounterERy(SetupStateStore* store,
                                                                              uint64_t& counter) {
  const uint32_t started = bench::nowUs();
  const bool reserved = __real__ZN16inventatory_scan15SetupStateStore23reserveTransportCounterERy(store, counter);
  bench::note(Probe::Counter, started, bench::nowUs() - started, reserved ? 1 : 0);
  return reserved;
}

size_t __real__ZN11Preferences8putBytesEPKcPKvj(Preferences* store, const char* key, const void* value, size_t length);
size_t __wrap__ZN11Preferences8putBytesEPKcPKvj(Preferences* store, const char* key, const void* value,
                                                size_t length) {
  const uint32_t started = bench::nowUs();
  const size_t written = __real__ZN11Preferences8putBytesEPKcPKvj(store, key, value, length);
  bench::note(Probe::FlashWrite, started, bench::nowUs() - started, static_cast<uint16_t>(written));
  return written;
}

}  // extern "C"
