// Inventatory Scan R1
// Scans labels, presses keys and sets the battery voltage for the bench build.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "bench_hands.h"

#include "bench_meter.h"
#include "config/config.h"

#include <Arduino.h>
#include <driver/uart.h>
#include <freertos/FreeRTOS.h>
#include <soc/gpio_reg.h>

#include <atomic>
#include <cstring>

namespace bench {

namespace {

// 9600 baud, ten bits for a byte.
constexpr uint32_t kByteUs = 1042;
constexpr std::size_t kLabelBytes = 1030;
uint8_t gLabel[kLabelBytes];
std::size_t gLabelLength = 0;
std::size_t gLabelTaken = 0;
uint32_t gLabelStartedUs = 0;
std::atomic_bool gLabelOnItsWay{false};

portMUX_TYPE gHeardLock = portMUX_INITIALIZER_UNLOCKED;
uint8_t gHeard[512];
std::size_t gHeardLength = 0;

constexpr char kKeys[] = "123A456B789C*0#D";
constexpr uint8_t kRowPins[] = {KEYPAD_ROW_1_PIN, KEYPAD_ROW_2_PIN, KEYPAD_ROW_3_PIN, KEYPAD_ROW_4_PIN};
constexpr uint8_t kColumnPins[] = {KEYPAD_COLUMN_1_PIN, KEYPAD_COLUMN_2_PIN, KEYPAD_COLUMN_3_PIN,
                                   KEYPAD_COLUMN_4_PIN};
std::atomic<uint16_t> gHeldKeys{0};
std::atomic<uint32_t> gHeldSinceUs{0};
std::atomic<uint32_t> gHeldForUs{0};

constexpr std::size_t kPins = 11;  // the ADC pins are 1 to 10
std::atomic_int gMillivolts[kPins] = {{-1}, {-1}, {-1}, {-1}, {-1}, {-1}, {-1}, {-1}, {-1}, {-1}, {-1}};

}  // namespace

bool sendLabel(const uint8_t* bytes, std::size_t length) {
  if (gLabelOnItsWay || length == 0 || length > kLabelBytes) return false;
  std::memcpy(gLabel, bytes, length);
  gLabelLength = length;
  gLabelTaken = 0;
  gLabelStartedUs = nowUs();
  note(Probe::LabelArrived, gLabelStartedUs, static_cast<uint32_t>(length) * kByteUs, static_cast<uint16_t>(length));
  gLabelOnItsWay = true;
  return true;
}

// How many bytes have arrived and were not read yet.
static int labelBytesWaiting() {
  if (!gLabelOnItsWay) return 0;
  const std::size_t arrived = min(gLabelLength, static_cast<std::size_t>((nowUs() - gLabelStartedUs) / kByteUs));
  return static_cast<int>(arrived - gLabelTaken);
}

static int takeLabelByte() {
  const int byte = gLabel[gLabelTaken++];
  if (gLabelTaken == gLabelLength) gLabelOnItsWay = false;
  return byte;
}

void sendToModule(const uint8_t* bytes, std::size_t length, uint32_t baud) {
  uint32_t usual = 0;
  uart_get_baudrate(UART_NUM_1, &usual);
  uart_set_baudrate(UART_NUM_1, baud);
  uart_write_bytes(UART_NUM_1, bytes, length);
  uart_wait_tx_done(UART_NUM_1, pdMS_TO_TICKS(2000));
  uart_set_baudrate(UART_NUM_1, usual);
}

std::size_t heardFromModule(uint8_t* bytes, std::size_t limit) {
  portENTER_CRITICAL(&gHeardLock);
  const std::size_t length = min(gHeardLength, limit);
  std::memcpy(bytes, gHeard, length);
  gHeardLength = 0;
  portEXIT_CRITICAL(&gHeardLock);
  const int waiting = uart_read_bytes(UART_NUM_1, bytes + length, limit - length, 0);
  return length + (waiting > 0 ? static_cast<std::size_t>(waiting) : 0U);
}

static int remember(int byte) {
  portENTER_CRITICAL(&gHeardLock);
  if (byte >= 0 && gHeardLength < sizeof(gHeard)) gHeard[gHeardLength++] = static_cast<uint8_t>(byte);
  portEXIT_CRITICAL(&gHeardLock);
  return byte;
}

bool holdKeys(const char* keys, uint32_t ms) {
  uint16_t held = 0;
  for (const char* key = keys; *key != '\0'; ++key) {
    const char* place = std::strchr(kKeys, *key);
    if (place == nullptr) return false;
    held |= static_cast<uint16_t>(1U << (place - kKeys));
  }
  gHeldSinceUs = nowUs();
  gHeldForUs = ms * 1000U;
  gHeldKeys = held;
  note(Probe::KeyClosed, gHeldSinceUs, gHeldForUs, held);
  return true;
}

// The firmware pulls one column low and then reads the rows, so the output register says which column it asks for.
static bool keyClosedOnRow(uint8_t pin) {
  const uint16_t held = gHeldKeys;
  if (held == 0) return false;
  if (nowUs() - gHeldSinceUs >= gHeldForUs) {
    gHeldKeys = 0;
    return false;
  }
  for (std::size_t row = 0; row < 4; ++row) {
    if (kRowPins[row] != pin) continue;
    const uint32_t drivenLow = REG_READ(GPIO_ENABLE_REG) & ~REG_READ(GPIO_OUT_REG);
    for (std::size_t column = 0; column < 4; ++column) {
      const bool asked = (drivenLow >> kColumnPins[column] & 1U) != 0U;
      if (asked && (held >> (row * 4 + column) & 1U) != 0U) return true;
    }
  }
  return false;
}

bool moduleHasPower() {
  const auto line = static_cast<gpio_num_t>(GM65_RX_PIN);
  gpio_set_pull_mode(line, GPIO_PULLDOWN_ONLY);
  delay(5);
  const bool high = gpio_get_level(line) == 1;
  gpio_set_pull_mode(line, GPIO_PULLUP_ONLY);
  return high;
}

bool setMillivolts(int pin, int millivolts) {
  if (pin < 1 || pin >= static_cast<int>(kPins)) return false;
  gMillivolts[pin] = millivolts;
  return true;
}

}  // namespace bench

extern "C" {

int __real__ZN14HardwareSerial9availableEv(HardwareSerial* serial);
int __wrap__ZN14HardwareSerial9availableEv(HardwareSerial* serial) {
  const int waiting = bench::labelBytesWaiting();
  return waiting > 0 ? waiting : __real__ZN14HardwareSerial9availableEv(serial);
}

int __real__ZN14HardwareSerial4readEv(HardwareSerial* serial);
int __wrap__ZN14HardwareSerial4readEv(HardwareSerial* serial) {
  return bench::labelBytesWaiting() > 0 ? bench::takeLabelByte()
                                         : bench::remember(__real__ZN14HardwareSerial4readEv(serial));
}

int __real_digitalRead(uint8_t pin);
int __wrap_digitalRead(uint8_t pin) { return bench::keyClosedOnRow(pin) ? LOW : __real_digitalRead(pin); }

uint32_t __real_analogReadMilliVolts(uint8_t pin);
uint32_t __wrap_analogReadMilliVolts(uint8_t pin) {
  const int set = pin < bench::kPins ? bench::gMillivolts[pin].load() : -1;
  return set >= 0 ? static_cast<uint32_t>(set) : __real_analogReadMilliVolts(pin);
}

}  // extern "C"
