// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Power off, standby and an empty battery: none of them may come between a scan and flash.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "U8g2lib.h"
#include "WiFi.h"

#include <algorithm>
#include <string>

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
  // Screen, module and keys: their pins were held in deep sleep.
  bench.scan("0042");
  TEST_ASSERT_TRUE(bench.shows("Code 0042"));
  bench.press('2');
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("1234:+1 0042:+2", bench.pc.stock());
}

APP_TEST(test_app_starts_after_a_reset_that_left_the_adc_in_reset) {
  Bench bench;
  bench.powerOnAndConnect();
  hostBoard().adcInReset = true;
  bench.reset();
  bench.run(15000);
  TEST_ASSERT_EQUAL_INT(2, bench.boots());
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  bench.scan("0042");
  TEST_ASSERT_TRUE(bench.shows("Code 0042"));
}

APP_TEST(test_app_joins_wifi_during_the_splash) {
  Bench bench;
  const int joins = WiFi.joinAttempts();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Ready to scan"); }, 3000));
  TEST_ASSERT_TRUE(WiFi.isConnected());
  TEST_ASSERT_EQUAL_INT(joins + 1, WiFi.joinAttempts());
}

APP_TEST(test_app_looks_for_the_wifi_where_it_was) {
  Bench bench;
  bench.powerOnAndConnect();
  TEST_ASSERT_EQUAL_INT32(0, WiFi.searchedFrom());

  bench.hold("*", 5000);
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);
  bench.press('*');
  bench.run(3000);
  TEST_ASSERT_EQUAL_INT32(6, WiFi.searchedFrom());
  TEST_ASSERT_TRUE(WiFi.isConnected());
}

// Away from the desk the scanner looks for its PC most of the time.
APP_TEST(test_app_wifi_sleeps_while_the_scanner_looks_for_the_pc) {
  Bench bench;
  hostNetwork().mdnsTakesMs = 3000;
  bench.pcRunning(false);
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([] { return hostNetwork().mdnsQueries > 0; }, 10000));
  bench.scanAndPress("1234", "A");
  for (int step = 0; step < 3000; ++step) {
    bench.run(10);
    TEST_ASSERT_TRUE(WiFi.sleeping());
  }
}

// The network task looks for the PC, 3 s at a time. Off waits for it, but not that long: 4 s of holding the key,
// 2 s for the picture, and 1 s for the network.
APP_TEST(test_app_powers_off_quickly_while_it_looks_for_the_pc) {
  long long slowest = 0;
  for (unsigned long moment = 0; moment < 5000; moment += 500) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.run(moment);
    const auto pressed = benchClockUs();
    bench.hold("*", 5000);
    TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.isOn(); }, 10000));
    slowest = std::max(slowest, benchClockUs() - pressed);
  }
  TEST_ASSERT_LESS_THAN(7500, static_cast<int>(slowest / 1000));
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

// The number on the screen, which takes turns with the time that is left.
int batteryPercent(Bench& bench) {
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("%\n"); }, 30000));
  const std::string screen = bench.screen();
  return std::stoi(screen.substr(screen.rfind('\n', screen.find("%\n")) + 1));
}

// The cell recovers when nothing uses it, and then its voltage looks like more charge than there is. After a short time
// off the scanner still knows better.
APP_TEST(test_app_the_charge_is_still_known_after_a_short_power_off) {
  Bench bench;
  bench.batteryMillivolts(4100);
  bench.powerOnAndConnect();
  bench.batteryMillivolts(3750);
  bench.run(20UL * 60000UL);
  bench.batteryMillivolts(3900);
  bench.run(30000);
  const int before = batteryPercent(bench);
  bench.hold("*", 5000);
  bench.run(5UL * 60000UL);
  TEST_ASSERT_FALSE(bench.isOn());
  bench.hold("*", 100);
  bench.run(12000);
  TEST_ASSERT_INT_WITHIN(5, before, batteryPercent(bench));
}

// An amount on the screen is not in flash yet, and nothing would say that it is gone.
APP_TEST(test_app_no_key_switches_off_while_an_amount_is_open) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scan("1234");
  bench.press('3');
  bench.hold("*", 6000);
  bench.hold("D", 2500);
  TEST_ASSERT_TRUE(bench.isOn());
  TEST_ASSERT_TRUE(bench.shows("Code 1234"));
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("1234:+3", bench.pc.stock());
}

APP_TEST(test_app_an_open_amount_survives_the_sleep_timer_and_the_dock) {
  Bench bench;
  bench.powerOnAndConnect();
  // Quick settings: energy saving on, then dock mode on.
  for (const char key : std::string("C221CC")) bench.press(key);
  for (const char key : std::string("C224CC")) bench.press(key);
  bench.scan("1234");
  bench.press('7');
  bench.run(20UL * 60000UL);
  bench.charger(true, true);
  bench.run(30000);
  TEST_ASSERT_TRUE(bench.isOn());
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("1234:+7", bench.pc.stock());
}

APP_TEST(test_app_standby_stops_wifi_and_wakes_into_a_working_scanner) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.hold("D", 2500);
  EXPECT_TEXT("", bench.screen());
  bench.run(2000);
  const int requests = bench.pc.requests();
  const int pictures = hostPanel().pictures;
  bench.run(60000);
  TEST_ASSERT_EQUAL_INT(requests, bench.pc.requests());
  TEST_ASSERT_EQUAL_INT(pictures, hostPanel().pictures);
  TEST_ASSERT_EQUAL_UINT32(80, hostBoard().cpuMhz);

  bench.hold("D", 2500);
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  TEST_ASSERT_EQUAL_UINT32(240, hostBoard().cpuMhz);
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
    // A search for the PC that just began takes 3 s, and Wi-Fi goes off after it.
    bench.run(5000);
    TEST_ASSERT_EQUAL_INT_MESSAGE(WIFI_OFF, WiFi.getMode(), std::to_string(early).c_str());
  }
  TEST_ASSERT_GREATER_THAN(0, standbys);
}

APP_TEST(test_app_a_key_ends_the_energy_saving_sleep) {
  Bench bench;
  bench.powerOnAndConnect();
  // Menu, settings, energy saving, on.
  for (const char key : std::string("C221CC")) bench.press(key);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.screen().empty(); }, 400000));
  bench.press('5');
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  bench.scanAndPress("1234", "A");
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_the_charger_ends_the_low_battery_warning) {
  Bench bench;
  bench.batteryMillivolts(3400);
  bench.charger(true, true);
  bench.powerOnAndConnect();
  bench.charger(false, false);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Battery low"); }));
  bench.charger(true, true);
  bench.run(5000);
  bench.scanAndPress("1234", "A");
  bench.run(5000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_taking_the_scanner_off_its_dock_wakes_it) {
  Bench bench;
  bench.powerOnAndConnect();
  // Menu, settings, energy saving, dock mode on.
  for (const char key : std::string("C224CC")) bench.press(key);
  bench.charger(true, true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.screen().empty(); }, 60000));
  bench.charger(false, false);
  // The module needs a moment to wake.
  bench.run(3000);
  TEST_ASSERT_FALSE(bench.screen().empty());
  bench.scanAndPress("1234", "A");
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}
