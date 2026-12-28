// Inventatory Scan R1
// Tests that the setup of the scanner module isn't misled by a damaged answer.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "InventatoryScanGm65Frame.h"
#include "gm65/gm65_setup.h"

#include <unity.h>

#include <vector>

using namespace inventatory_scan;

namespace {

constexpr uint32_t kAnsweredAtMs = 40;
constexpr uint8_t kReadCommand = 0x07;
constexpr uint8_t kWriteCommand = 0x08;

// The type of the next command after these bytes came for the first one. 0 when it still waits for an answer.
uint8_t commandAfter(const std::vector<uint8_t>& bytes) {
  Gm65Setup setup;
  uint8_t command[Gm65Setup::kLongestCommand] = {};
  setup.start(0);
  TEST_ASSERT_GREATER_THAN(0, setup.next(20, command));
  for (const uint8_t byte : bytes) setup.receive(byte, kAnsweredAtMs);
  return setup.next(kAnsweredAtMs + 30, command) == 0 ? 0 : command[2];
}

std::vector<uint8_t> accepted() {
  std::vector<uint8_t> answer = {0x02, 0x00, 0x00, 0x01, 0x00};
  const uint16_t crc = gm65Crc16(answer.data() + 2, 3);
  answer.push_back(static_cast<uint8_t>(crc >> 8U));
  answer.push_back(static_cast<uint8_t>(crc));
  return answer;
}

}  // namespace

void test_host_the_module_setup_goes_on_after_a_good_answer() {
  TEST_ASSERT_EQUAL_HEX8(kWriteCommand, commandAfter(accepted()));
}

void test_host_a_damaged_answer_of_the_module_does_not_count() {
  for (std::size_t index = 0; index < accepted().size(); ++index) {
    auto answer = accepted();
    answer[index] ^= 0x10U;
    TEST_ASSERT_EQUAL_HEX8(0, commandAfter(answer));
  }
}

// The module was woken twice, so it answers twice.
void test_host_a_late_answer_does_not_count_as_the_settings() {
  Gm65Setup setup;
  uint8_t command[Gm65Setup::kLongestCommand] = {};
  uint32_t now = 0;
  setup.start(now);
  // Wake, lamp, and then it asks for the settings.
  for (const uint8_t type : {kWriteCommand, kWriteCommand, kReadCommand}) {
    now += 30;
    TEST_ASSERT_GREATER_THAN(0, setup.next(now, command));
    TEST_ASSERT_EQUAL_HEX8(type, command[2]);
    for (const uint8_t byte : accepted()) setup.receive(byte, now + 5);
  }
  TEST_ASSERT_EQUAL_UINT32(0, setup.next(now + 30, command));
}

// It would not fit, and waiting for its end would swallow the real answer.
void test_host_an_answer_that_is_too_long_is_dropped() {
  std::vector<uint8_t> bytes = {0x02, 0x00, 0x00, 0xFF};
  for (const uint8_t byte : accepted()) bytes.push_back(byte);
  TEST_ASSERT_EQUAL_HEX8(kWriteCommand, commandAfter(bytes));
}
