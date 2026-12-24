// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Pairing: the scanner asks for it when it is not paired, and a half-finished one never counts.
#include "app_test.h"
#include "bench.h"

#include "BLEDevice.h"
#include "InventatoryScanErrorCodes.h"

using namespace inventatory_scan;

namespace {
constexpr char kNewToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";
}

APP_TEST(test_app_pairs_with_the_code_on_the_screen) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));

  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
  bench.scanAndPress("1234", "A");
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());

  bench.cutPower();
  bench.powerOnAndConnect();
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
}

APP_TEST(test_app_power_cut_while_pairing) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.unpair();
    bench.powerOn();
    bench.run(1000);
    host_nvs::faults().stopChipAfterWrites = write;
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(20000);
    const bool cut = !bench.isOn();
    host_nvs::reboot();
    if (cut) {
      bench.powerOn();
      bench.run(10000);
      // Paired in full, or not at all. Never a scanner that looks paired and cannot reach the PC.
      if (!bench.shows("Pair this scanner")) {
        TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
        continue;
      }
      TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    }
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
    if (!cut) return;
  }
}

// Flash refuses one write. What the scanner shows then is still true after the next start.
APP_TEST(test_app_one_failed_write_while_pairing_is_no_surprise_later) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.unpair();
    bench.powerOn();
    bench.run(1000);
    host_nvs::reboot();
    host_nvs::faults().failOneWriteAfter = write;
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(20000);
    const bool ready = bench.shows("Ready to scan");
    const auto writes = host_nvs::writes();
    bench.cutPower();
    host_nvs::reboot();
    bench.powerOnAndConnect();
    TEST_ASSERT_EQUAL_MESSAGE(ready, bench.shows("Ready to scan"), std::to_string(write).c_str());
    if (write > writes) return;
  }
}

APP_TEST(test_app_pairing_again_keeps_the_waiting_scans) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "3A");
  bench.run(4000);

  bench.hold("#", 2500);
  TEST_ASSERT_TRUE(bench.shows("Pair with new PC?"));
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pair this scanner"); }, 10000));
  TEST_ASSERT_EQUAL_INT(2, bench.boots());
  EXPECT_TEXT("1234:+3", bench.queue());

  bench.pcRunning(true);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  bench.run(20000);
  EXPECT_TEXT("1234:+3", bench.pc.stock());
}

APP_TEST(test_app_wrong_pairing_codes_lock_until_a_key_is_pressed) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  for (int attempt = 0; attempt < 3; ++attempt) {
    TEST_ASSERT_FALSE(hostBluetooth().pair(hostBluetooth().passkey + 1U));
    bench.run(200);
  }
  TEST_ASSERT_TRUE(bench.shows("Pairing locked"));
  TEST_ASSERT_FALSE(hostBluetooth().pair(hostBluetooth().passkey));
  bench.press('A');
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
}

APP_TEST(test_app_pairing_opens_again_after_the_five_minutes) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pairing locked"); }, 310000));
  bench.press('A');
  bench.run(60000);
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
}

APP_TEST(test_app_pairing_can_be_repeated_after_wifi_failed) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  bench.wifi(false);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kWifiNotJoinedCode); }));
  bench.wifi(true);
  // The PC ends the connection, and the scanner shows a new code.
  hostBluetooth().server.disconnect(0);
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
}
