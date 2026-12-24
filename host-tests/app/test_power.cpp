// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Power off, standby and an empty battery: none of them may come between a scan and flash.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "WiFi.h"

using namespace inventatory_scan;
using host_tasks::ChipStop;

APP_TEST(test_app_powers_off_with_the_star_key_and_wakes_with_it) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "A");
  bench.run(4000);
  bench.hold("*", 5000);
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);
  EXPECT_TEXT("1234:+1", bench.queue());

  // Two hours in a drawer.
  bench.run(2UL * 60UL * 60UL * 1000UL);
  bench.pcRunning(true);
  bench.press('*');
  TEST_ASSERT_EQUAL_INT(2, bench.boots());
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_power_off_during_a_sync_counts_the_scan_once) {
  Bench bench;
  bench.powerOnAndConnect();
  // The PC books the scan, and the answer never arrives.
  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = true; });
  bench.scanAndPress("1234", "A");
  bench.run(4000);
  bench.hold("*", 5000);
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);

  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = false; });
  bench.press('*');
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

APP_TEST(test_app_an_empty_battery_powers_off_and_keeps_the_scans) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "A");
  bench.run(4000);
  bench.batteryMillivolts(3000);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.lastStop() == ChipStop::DeepSleep; }, 120000));
  EXPECT_TEXT("1234:+1", bench.queue());

  // Not charged yet: it says so and goes off again.
  bench.press('*');
  bench.run(10000);
  TEST_ASSERT_FALSE(bench.isOn());

  bench.batteryMillivolts(4000);
  bench.charger(true, true);
  bench.pcRunning(true);
  bench.press('*');
  bench.run(30000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_standby_stops_wifi_and_wakes_into_a_working_scanner) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.hold("D", 2500);
  EXPECT_TEXT("", bench.screen());
  bench.run(2000);
  const int requests = bench.pc.requests();
  bench.run(60000);
  TEST_ASSERT_EQUAL_INT(requests, bench.pc.requests());

  bench.hold("D", 2500);
  bench.scanAndPress("1234", "A");
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_an_update_asked_for_in_standby_wakes_the_scanner) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.hold("D", 2500);
  EXPECT_TEXT("", bench.screen());
  bench.hold("*D", 2500);
  // The PC has none.
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kNoUpdateCode); }, 130000));
  bench.press('C');
  bench.run(1000);
  bench.scanAndPress("1234", "A");
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

// The update question ends after a minute without an answer. D, held since shortly before, then starts standby
// in the same moment. Wi-Fi must go off whatever that moment is.
APP_TEST(test_app_standby_right_after_an_update_attempt_turns_wifi_off) {
  int standbys = 0;
  for (unsigned long early = 1960; early < 2080; early += 5) {
    Bench bench;
    bench.offerUpdate();
    bench.powerOnAndConnect();
    bench.openUpdate();
    bench.run(60000 - early);
    bench.hold("D", 2500);
    if (!bench.screen().empty()) continue;
    ++standbys;
    bench.run(2000);
    TEST_ASSERT_EQUAL_INT_MESSAGE(WIFI_OFF, WiFi.getMode(), std::to_string(early).c_str());
  }
  TEST_ASSERT_GREATER_THAN(0, standbys);
}
