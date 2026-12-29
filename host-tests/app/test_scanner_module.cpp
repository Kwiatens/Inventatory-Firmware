// Inventatory Scan R1
// Tests how the scanner module starts, goes to sleep and comes back.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanGm65Frame.h"
#include "config/config.h"

#include <random>

using namespace inventatory_scan;

namespace {

bool reads(Bench& bench, const std::string& label) {
  bench.forgetScreens();
  bench.scan(label);
  const bool shown = bench.runUntil([&] { return bench.shows("Code " + label); }, 500);
  if (shown) bench.press('C');
  return shown;
}

// The settings are saved in the module, so the next start only has to look at them.
APP_TEST(test_app_a_new_module_gets_its_settings_once) {
  Bench bench;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 5000));
  TEST_ASSERT_EQUAL_INT(1, hostBoard().scanner.saves);
  const auto settings = hostBoard().scanner.saved;

  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 2000));
  TEST_ASSERT_EQUAL_INT(1, hostBoard().scanner.saves);
  TEST_ASSERT_TRUE(settings == hostBoard().scanner.settings);
}

APP_TEST(test_app_one_wrong_setting_is_corrected_and_the_others_stay) {
  Bench bench;
  bench.powerOn();
  bench.run(3000);
  const auto right = hostBoard().scanner.saved;
  // Somebody scanned the code "QR codes off" from the module's manual.
  hostBoard().scanner.saved[0x003F] = 0x00;
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 5000));
  TEST_ASSERT_TRUE(right == hostBoard().scanner.saved);
}

void standbyAndBack(Bench& bench) {
  bench.hold("D", 2300);
  bench.run(3000);
  bench.hold("D", 2300);
  bench.run(1500);
}

constexpr HostScannerModule::Odd kOddKinds[] = {HostScannerModule::Odd::AnswersError, HostScannerModule::Odd::KeepsItsOwn,
                                                HostScannerModule::Odd::SaysNothing};

APP_TEST(test_app_a_module_without_some_settings_still_reads) {
  for (const auto odd : kOddKinds) {
    for (const int address : {0x0005, 0x0051}) {
      Bench bench;
      auto& module = hostBoard().scanner;
      module.odd = odd;
      module.oddAddress = address;
      module.saved[static_cast<uint16_t>(address)] = module.settings[static_cast<uint16_t>(address)] = 0x02;
      bench.powerOnAndConnect();
      bench.run(8000);
      TEST_ASSERT_TRUE(reads(bench, "1234"));
      TEST_ASSERT_EQUAL_HEX8(0x21, module.saved[0x0060]);
      for (int round = 0; round < 3; ++round) {
        standbyAndBack(bench);
        bench.run(2000);
        TEST_ASSERT_TRUE(reads(bench, "5678"));
      }
      // Every save wears out the module's flash.
      TEST_ASSERT_EQUAL_INT(1, module.saves);
      TEST_ASSERT_FALSE(bench.everShowed(kScannerFaultCode));
    }
  }
}

// Without these no label arrives, so somebody has to hear about it.
APP_TEST(test_app_a_module_that_cannot_read_labels_gets_the_mark) {
  for (const auto odd : kOddKinds) {
    for (const uint16_t address : {0x0000, 0x000D, 0x003F, 0x0054, 0x0060}) {
      Bench bench;
      auto& module = hostBoard().scanner;
      module.odd = odd;
      module.oddAddress = address;
      module.saved[address] = module.settings[address] = 0x40;
      bench.powerOn();
      TEST_ASSERT_TRUE_MESSAGE(bench.runUntil([&] { return bench.shows(kScannerFaultCode); }, 17000),
                               std::to_string(address).c_str());
    }
  }
}

APP_TEST(test_app_a_module_that_knows_fewer_commands_still_reads) {
  using Missing = void (*)(HostScannerModule&);
  const Missing missing[] = {[](HostScannerModule& module) { module.sendsAllSettings = false; },
                             [](HostScannerModule& module) { module.oddAddress = kGm65FunctionZone; }};
  for (const Missing miss : missing) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.run(5000);
    miss(hostBoard().scanner);
    bench.cutPower();
    bench.powerOn();
    bench.run(3000);
    TEST_ASSERT_TRUE(reads(bench, "1234"));
    // The lamp and the reading were switched off for the sleep.
    standbyAndBack(bench);
    bench.run(3000);
    TEST_ASSERT_TRUE(reads(bench, "5678"));
  }
}

APP_TEST(test_app_a_save_without_an_answer_is_not_repeated) {
  for (const bool reloads : {false, true}) {
    Bench bench;
    hostBoard().scanner.confirmsSaves = false;
    hostBoard().scanner.reloadsOnWake = reloads;
    bench.powerOn();
    bench.run(20000);
    TEST_ASSERT_TRUE(reads(bench, "1234"));
    TEST_ASSERT_EQUAL_INT(1, hostBoard().scanner.saves);
  }
}

int timesReady() {
  const std::string log = hostBoard().logText();
  int count = 0;
  for (std::size_t at = 0; (at = log.find("GM65 ready", at)) != std::string::npos; ++at) ++count;
  return count;
}

// The module can't be set up, but it still has its settings from the last time.
APP_TEST(test_app_labels_arrive_although_the_module_hears_nothing) {
  NEEDS_THE_LOG();
  Bench bench;
  bench.powerOn();
  bench.run(5000);
  hostBoard().scanner.hears = false;
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kScannerFaultCode); }, 10000));
  for (const char* label : {"1234", "5678", "1235"}) TEST_ASSERT_TRUE(reads(bench, label));

  const int before = timesReady();
  hostBoard().scanner.hears = true;
  TEST_ASSERT_TRUE(bench.runUntil([&] { return timesReady() > before; }, 3000));
  TEST_ASSERT_TRUE(reads(bench, "5679"));
  TEST_ASSERT_FALSE(bench.shows(kScannerFaultCode));
}

APP_TEST(test_app_one_lost_command_or_answer_does_no_harm) {
  for (int lost = 0; lost < 70; ++lost) {
    Bench bench;
    int count = 0;
    hostBoard().scanner.loses = [&] { return count++ == lost; };
    bench.powerOnAndConnect();
    bench.run(6000);
    const std::string which = std::to_string(lost);
    TEST_ASSERT_TRUE_MESSAGE(reads(bench, "1234"), which.c_str());
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x94, hostBoard().scanner.settings[0x0013], which.c_str());
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed(kScannerFaultCode), which.c_str());
  }
}

void startWithoutHearing(Bench& bench) {
  bench.powerOn();
  bench.run(3000);
  hostBoard().scanner.hears = false;
  bench.cutPower();
  bench.powerOn();
}

// A label can come at the moment when the setup lets the labels through. Its last digits could be another part.
APP_TEST(test_app_half_a_label_is_never_another_part) {
  NEEDS_THE_LOG();
  unsigned long gaveUpAt = 0;
  {
    Bench bench;
    startWithoutHearing(bench);
    while (hostBoard().logText().find("GM65 does not answer") == std::string::npos) bench.run(1);
    gaveUpAt = millis();
  }
  for (unsigned long moment = gaveUpAt - 20; moment < gaveUpAt + 5; ++moment) {
    Bench bench;
    startWithoutHearing(bench);
    while (millis() < moment) bench.run(1);
    // One digit in each millisecond, like at 9600 baud.
    for (const char digit : std::string("56781234\r\n")) {
      hostBoard().scanner.send(std::string(1, digit));
      bench.run(1);
    }
    bench.run(1500);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("Code 1234"), std::to_string(moment).c_str());
    if (!bench.shows("Menu")) bench.press('C');
    TEST_ASSERT_TRUE_MESSAGE(reads(bench, "5679"), std::to_string(moment).c_str());
  }
}

APP_TEST(test_app_only_one_label_is_lost_when_the_setup_gives_up) {
  NEEDS_THE_LOG();
  Bench bench;
  startWithoutHearing(bench);
  // The setup takes labels until it gives up after 5 s.
  while (hostBoard().logText().find("GM65 does not answer") == std::string::npos) {
    hostBoard().scanner.send("1234\r\n");
    bench.run(5);
  }
  bench.run(200);
  TEST_ASSERT_TRUE(reads(bench, "5678"));
}

APP_TEST(test_app_a_bad_wire_to_the_module_never_stops_the_reading) {
  for (uint32_t seed = 1; seed <= 60; ++seed) {
    Bench bench;
    bench.powerOn();
    bench.run(5000);
    std::mt19937 random(seed);
    // From 1 to 90 of 100 commands and answers get lost.
    hostBoard().scanner.loses = [&] { return random() % 100 < seed * 3 / 2; };
    bench.cutPower();
    bench.powerOnAndConnect();
    bench.run(5000);
    const std::string which = std::to_string(seed);
    // The setup gives up 15 s after the first answer.
    const auto before = benchClockUs();
    while (!reads(bench, "1234")) TEST_ASSERT_LESS_THAN_MESSAGE(17000000, benchClockUs() - before, which.c_str());

    hostBoard().scanner.loses = nullptr;
    standbyAndBack(bench);
    TEST_ASSERT_TRUE_MESSAGE(reads(bench, "5678"), which.c_str());
    TEST_ASSERT_FALSE_MESSAGE(bench.shows(kScannerFaultCode), which.c_str());
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, hostBoard().scanner.saves, which.c_str());
  }
}

// The lamp and the reading are off after a sleep, so that one command must not get lost.
APP_TEST(test_app_a_bad_wire_does_not_leave_the_module_asleep) {
  for (uint32_t seed = 1; seed <= 60; ++seed) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.run(5000);
    bench.hold("D", 2300);
    bench.run(3000);
    std::mt19937 random(seed);
    hostBoard().scanner.loses = [&] { return random() % 100 < 20 + seed / 2; };
    bench.hold("D", 2300);
    const auto before = benchClockUs();
    while (!reads(bench, "1234")) {
      TEST_ASSERT_LESS_THAN_MESSAGE(25000000, benchClockUs() - before, std::to_string(seed).c_str());
    }
  }
}

// A loose plug, for example. The module comes back with its old settings.
APP_TEST(test_app_the_module_gets_its_settings_although_its_power_fails) {
  for (unsigned long moment = 0; moment < 3000; moment += 60) {
    Bench bench;
    bench.powerOn();
    bench.run(moment);
    hostBoard().scanner.losePower();
    bench.run(6000);
    TEST_ASSERT_TRUE_MESSAGE(reads(bench, "1234"), std::to_string(moment).c_str());
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(0x94, hostBoard().scanner.settings[0x0013], std::to_string(moment).c_str());
  }
}

APP_TEST(test_app_the_keys_work_while_the_module_is_silent) {
  Bench bench;
  hostBoard().scanner.connected = false;
  bench.powerOn();
  bench.press('C');
  TEST_ASSERT_TRUE(bench.shows("Menu"));
}

APP_TEST(test_app_a_module_that_comes_back_works_without_a_restart) {
  Bench bench;
  hostBoard().scanner.connected = false;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kScannerFaultCode); }, 10000));
  bench.run(60000);
  hostBoard().scanner.connected = true;
  TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.shows(kScannerFaultCode); }, 3000));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 1000));
  TEST_ASSERT_EQUAL_INT(1, bench.boots());
}

// It needs 400 bytes, and the firmware's own commands have too few of them.
APP_TEST(test_app_a_module_that_hangs_is_freed_before_anybody_notices) {
  Bench bench;
  hostBoard().scanner.hangsOnBootText = true;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 5000));
  TEST_ASSERT_FALSE(bench.everShowed(kScannerFaultCode));
}

APP_TEST(test_app_a_label_during_the_start_does_not_confuse_the_setup) {
  // A label that starts like an answer, and an answer with an impossible length.
  for (const std::string& bytes : {std::string("[)>\x1e\x02" "1234\r\n"), std::string("\x02\0\0\xff", 4)}) {
    for (unsigned long moment = 0; moment < 1500; moment += 10) {
      Bench bench;
      bench.later(moment, [&] { hostBoard().scanner.send(bytes); });
      bench.powerOn();
      bench.run(2300);
      const std::string when = std::to_string(bytes.size()) + " bytes after " + std::to_string(moment) + " ms";
      TEST_ASSERT_FALSE_MESSAGE(bench.shows("Code 1234"), when.c_str());
      TEST_ASSERT_TRUE_MESSAGE(reads(bench, "5678"), when.c_str());
      TEST_ASSERT_TRUE_MESSAGE(hostBoard().scanner.saved == hostBoard().scanner.settings, when.c_str());
    }
  }
}

// The loop can be busy for a while, for example with a slow flash write.
APP_TEST(test_app_the_longest_label_fits_into_the_uart) {
  Bench bench;
  bench.powerOn();
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kGm65MaxFrameBytes, hostBoard().uartRxBytes);
}

APP_TEST(test_app_the_module_is_ready_when_the_screen_says_so) {
  Bench bench;
  bench.powerOn();
  bench.run(3000);
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Ready to scan"); }, 3000));
  bench.scan("1234");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Code 1234"); }, 50));
}

// The lamp and the reading take more current than the rest of the scanner.
APP_TEST(test_app_the_module_sleeps_in_standby_and_reads_right_after_it) {
  Bench bench;
  bench.powerOnAndConnect();
  for (int time = 0; time < 5; ++time) {
    bench.hold("D", 2300);
    TEST_ASSERT_TRUE(hostBoard().scanner.asleep);
    TEST_ASSERT_EQUAL_INT(HIGH, hostBoard().pinLevel[GM65_TX_PIN]);
    bench.run(60000);
    TEST_ASSERT_TRUE(hostBoard().scanner.asleep);
    bench.hold("D", 2300);
    TEST_ASSERT_TRUE(bench.runUntil([&] { return reads(bench, "1234"); }, 1500));
  }
  // The module's flash wears out like every other.
  TEST_ASSERT_EQUAL_INT(1, hostBoard().scanner.saves);
}

APP_TEST(test_app_standby_and_power_off_end_quickly_without_the_module) {
  Bench bench;
  bench.powerOnAndConnect();
  hostBoard().scanner.connected = false;
  const auto before = benchClockUs();
  bench.hold("D", 2300);
  bench.run(10);
  TEST_ASSERT_LESS_THAN(3000000, benchClockUs() - before);
  bench.run(1000);
  bench.hold("D", 2300);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kScannerFaultCode); }, 10000));
  // Nobody has to wait for a module that is known to be silent.
  const auto again = benchClockUs();
  bench.hold("D", 2300);
  bench.run(10);
  TEST_ASSERT_LESS_THAN(4000000, benchClockUs() - again);
  bench.hold("D", 2300);
  bench.run(1000);
  bench.hold("*", 5000);
  bench.run(2000);
  TEST_ASSERT_FALSE(bench.isOn());
}

// The scanner is switched off again before the module was ready.
APP_TEST(test_app_the_module_sleeps_after_a_power_off_at_any_moment_of_the_start) {
  for (unsigned long moment = 0; moment < 1500; moment += 100) {
    Bench bench;
    bench.powerOn();
    bench.run(3000);
    bench.hold("*", 5000);
    bench.run(3000);
    TEST_ASSERT_FALSE(bench.isOn());
    TEST_ASSERT_TRUE(hostBoard().scanner.asleep);
    bench.press('*');
    bench.run(moment);
    bench.hold("*", 5000);
    bench.run(3000);
    TEST_ASSERT_FALSE(bench.isOn());
    TEST_ASSERT_TRUE_MESSAGE(hostBoard().scanner.asleep, std::to_string(moment).c_str());
  }
}

// An empty battery is the worst moment to leave the module and its lamp on.
APP_TEST(test_app_the_module_sleeps_when_the_battery_is_too_low_to_start) {
  for (const bool hangs : {false, true}) {
    Bench bench;
    hostBoard().scanner.hangsOnBootText = hangs;
    bench.batteryMillivolts(3000);
    bench.powerOn();
    TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.isOn(); }, 15000));
    TEST_ASSERT_TRUE_MESSAGE(hostBoard().scanner.asleep, hangs ? "hangs" : "works");
  }
}

APP_TEST(test_app_the_module_sleeps_when_the_battery_gets_empty_in_standby) {
  for (const unsigned long wakesInMs : {0UL, 100UL, 300UL}) {
    Bench bench;
    hostBoard().scanner.wakesInMs = wakesInMs;
    bench.powerOnAndConnect();
    bench.run(3000);
    bench.hold("D", 2300);
    bench.run(3000);
    bench.batteryMillivolts(3000);
    TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.isOn(); }, 200000));
    TEST_ASSERT_TRUE_MESSAGE(hostBoard().scanner.asleep, std::to_string(wakesInMs).c_str());
    const uint8_t mode = hostBoard().scanner.settings[kGm65LampZone];
    TEST_ASSERT_EQUAL_HEX8_MESSAGE(gm65SleepZoneValue(0xD6), mode, std::to_string(wakesInMs).c_str());
  }
}

}  // namespace
