// Inventatory Scan R1
// Checks that the LCD gets the bytes the firmware sends, with a stand-in that reads the wires like the real one.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "config/hardware.h"
#include "display/lcd.h"

#include <Arduino.h>
#include <U8g2lib.h>
#include <soc/gpio_struct.h>
#include <unity.h>

#include <vector>

using namespace inventatory_scan;

namespace {

constexpr uint8_t kClock = hardware::kLcdClockPin;
constexpr uint8_t kData = hardware::kLcdDataPin;

std::vector<uint8_t> everyByte() {
  std::vector<uint8_t> bytes;
  for (int value = 0; value < 256; ++value) bytes.push_back(static_cast<uint8_t>(value));
  return bytes;
}

}  // namespace

void test_host_the_lcd_receives_every_byte_as_it_was_sent() {
  std::vector<uint8_t> received;
  int bits = 0;
  bool clockWasUp = true;
  GPIO.levels = 0xFFFFFFFFU;
  GPIO.written = [&](uint32_t levels) {
    const bool clockUp = (levels >> kClock & 1U) != 0;
    if (clockUp && !clockWasUp) {
      if (bits % 8 == 0) received.push_back(0);
      received.back() = static_cast<uint8_t>(received.back() << 1U | (levels >> kData & 1U));
      ++bits;
    }
    clockWasUp = clockUp;
  };
  const auto sent = everyByte();
  sendLcdBytes(sent.data(), sent.size(), kClock, kData);
  GPIO.written = nullptr;

  TEST_ASSERT_EQUAL_INT(static_cast<int>(sent.size()) * 8, bits);
  TEST_ASSERT_TRUE(sent == received);
  // The other pins belong to somebody else.
  const uint32_t others = ~(1U << kClock | 1U << kData);
  TEST_ASSERT_EQUAL_HEX32(others, GPIO.levels & others);
}

void test_host_the_lcd_never_sees_data_change_while_the_clock_is_up() {
  uint32_t before = GPIO.levels = 0;
  bool changed = false;
  GPIO.written = [&](uint32_t levels) {
    const bool clockUp = (levels >> kClock & 1U) != 0 && (before >> kClock & 1U) != 0;
    changed = changed || (clockUp && ((levels ^ before) >> kData & 1U) != 0);
    before = levels;
  };
  const auto sent = everyByte();
  sendLcdBytes(sent.data(), sent.size(), kClock, kData);
  GPIO.written = nullptr;
  TEST_ASSERT_FALSE(changed);
}

// The LCD takes a bit when the clock goes up, and needs a moment for the data before and for the clock after it.
void test_host_the_lcd_gets_time_for_every_edge() {
  uint32_t lastEdge = 0;
  bool clockWasUp = true;
  int hurried = 0;
  GPIO.levels = 0xFFFFFFFFU;
  GPIO.written = [&](uint32_t levels) {
    const bool clockUp = (levels >> kClock & 1U) != 0;
    if (clockUp == clockWasUp) return;
    if (ESP.cycles == lastEdge) ++hurried;
    lastEdge = ESP.cycles;
    clockWasUp = clockUp;
  };
  const auto sent = everyByte();
  sendLcdBytes(sent.data(), sent.size(), kClock, kData);
  GPIO.written = nullptr;
  // The very first edge has nothing before it.
  TEST_ASSERT_LESS_THAN(2, hurried);
}

void test_host_only_the_bytes_for_the_lcd_go_past_u8g2() {
  constexpr uint8_t kSetDataOrCommand = 32;
  Lcd lcd(kClock, kData, 1, 2, 3);
  u8x8_t* wires = lcd.getU8x8();
  hostLcdMessages.clear();
  uint8_t bytes[] = {0xA5, 0x5A};
  TEST_ASSERT_EQUAL_UINT8(1, wires->send(wires, U8X8_MSG_BYTE_SEND, sizeof(bytes), bytes));
  TEST_ASSERT_TRUE(hostLcdMessages.empty());
  TEST_ASSERT_EQUAL_UINT8(1, wires->send(wires, kSetDataOrCommand, 1, nullptr));
  TEST_ASSERT_EQUAL_UINT32(1, hostLcdMessages.size());
}
