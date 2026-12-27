// Inventatory Scan R1
// Tests what the keys do, and what they must not do.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"

using namespace inventatory_scan;

namespace {

APP_TEST(test_app_d_opens_the_update_that_the_ready_screen_offers) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Update available"); }));
  bench.press('D');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Install update?"); }));
}

APP_TEST(test_app_the_settings_can_ask_for_an_update_too) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  for (const char key : std::string("C24")) bench.press(key);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Install update?"); }));
}

APP_TEST(test_app_keys_without_a_scan_book_nothing) {
  Bench bench;
  bench.powerOnAndConnect();
  for (const char key : std::string("25DAB#")) bench.press(key);
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  EXPECT_TEXT("", bench.pc.stock());
}

// A pocket presses more than one key, and that must not switch the scanner off.
APP_TEST(test_app_a_second_key_cancels_the_power_off) {
  for (const char second : {'D', '#'}) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.holdAndPress('*', 8000, second, 1500);
    bench.run(3000);
    TEST_ASSERT_TRUE(bench.isOn());
    TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
    bench.hold("*", 5000);
    bench.run(3000);
    TEST_ASSERT_FALSE(bench.isOn());
  }
}

// What opens during the hold must not stay behind "Powering off", where its keys still work.
APP_TEST(test_app_a_menu_or_a_label_during_the_hold_ends_the_power_off) {
  for (const bool label : {false, true}) {
    Bench bench;
    bench.powerOnAndConnect();
    if (label) {
      bench.holdAnd('*', 6000, 2000, [&] { bench.scan("1234"); });
    } else {
      bench.holdAndPress('*', 6000, 'C', 2000);
    }
    bench.run(1000);
    TEST_ASSERT_TRUE(bench.isOn());
    TEST_ASSERT_FALSE(bench.shows("Powering off"));
    TEST_ASSERT_TRUE(bench.shows(label ? "Code 1234" : "Menu"));
  }
}

APP_TEST(test_app_one_hold_of_d_counts_once_whatever_else_is_pressed) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.holdAndPress('D', 6000, '5', 3000);
  bench.run(1000);
  EXPECT_TEXT("", bench.screen());
  TEST_ASSERT_TRUE(hostBoard().logText().find("Waking from standby") == std::string::npos);
}

APP_TEST(test_app_no_scan_while_the_battery_warning_counts_down) {
  Bench bench;
  bench.batteryMillivolts(3400);
  bench.charger(true, true);
  bench.powerOnAndConnect();
  bench.charger(false, false);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Battery low"); }));
  bench.scanAndPress("1234", "5A");
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Battery low"));
  EXPECT_TEXT("", bench.queue());
  bench.charger(true, true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Ready to scan"); }, 5000));
}

APP_TEST(test_app_starts_without_its_scanner_module_and_says_so) {
  Bench bench;
  hostBoard().scanner.connected = false;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.everShowed("Scanner error"));
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows(kScannerFaultCode));
  bench.press('#');
  TEST_ASSERT_TRUE(bench.shows("Scanner not replying"));
  bench.press('C');
  bench.press('C');
  TEST_ASSERT_TRUE(bench.shows("Menu"));
}

}  // namespace
