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

#include <algorithm>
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

// The LCD takes a bit when the clock goes up. The wires need a moment for the data before that, and the LCD for each half
// of the clock. 60 cycles are 250 ns at 240 MHz.
void test_host_the_lcd_gets_time_for_every_edge() {
  constexpr uint32_t kHalfBit = 60;
  uint32_t lastEdge = 0;
  uint32_t shortest = UINT32_MAX;
  bool clockWasUp = false;
  bool first = true;
  GPIO.levels = 0;
  GPIO.written = [&](uint32_t levels) {
    const bool clockUp = (levels >> kClock & 1U) != 0;
    if (clockUp == clockWasUp) return;
    if (!first) shortest = std::min(shortest, ESP.cycles - lastEdge);
    first = false;
    lastEdge = ESP.cycles;
    clockWasUp = clockUp;
  };
  const auto sent = everyByte();
  sendLcdBytes(sent.data(), sent.size(), kClock, kData);
  GPIO.written = nullptr;
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kHalfBit, shortest);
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

// The numbers on the left are from u8g2_GetStrWidth() of the real library.
void test_host_a_text_is_as_wide_as_on_the_display() {
  U8G2 lcd;
  lcd.setFont(u8g2_font_helvR08_tf);
  TEST_ASSERT_EQUAL_INT(65, lcd.getStrWidth("Ready to scan"));
  TEST_ASSERT_EQUAL_INT(128, lcd.getStrWidth("Settings / Inventatory Scan"));
  TEST_ASSERT_EQUAL_INT(0, lcd.getStrWidth(""));
  lcd.setFont(u8g2_font_helvB08_tf);
  TEST_ASSERT_EQUAL_INT(145, lcd.getStrWidth("Queued scans cannot be read"));
  lcd.setFont(u8g2_font_profont15_tf);
  TEST_ASSERT_EQUAL_INT(104, lcd.getStrWidth("RC0603FR-0710KL"));
  lcd.setFont(u8g2_font_helvB14_tn);
  TEST_ASSERT_EQUAL_INT(50, lcd.getStrWidth("10000"));
}
