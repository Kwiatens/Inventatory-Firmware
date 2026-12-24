// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Firmware updates: only a complete, signed image starts, and one that does not work goes away again.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "esp_partition.h"
#include "host_firmware_slots.h"

using namespace inventatory_scan;
using host_tasks::ChipStop;
using State = HostFirmwareSlots::State;

APP_TEST(test_app_installs_a_signed_update_and_confirms_it_after_30_seconds) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));

  auto& slots = hostFirmwareSlots();
  TEST_ASSERT_EQUAL_INT(1, slots.running);
  TEST_ASSERT_EQUAL_UINT32(20000, slots.slots[1].image.size());
  bench.run(25000);
  TEST_ASSERT_TRUE(slots.slots[1].state == State::PendingVerify);
  bench.run(10000);
  TEST_ASSERT_TRUE(slots.slots[1].state == State::Valid);
}

APP_TEST(test_app_an_update_that_restarts_early_goes_back) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  bench.run(10000);
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().running);
}

APP_TEST(test_app_an_update_that_cannot_open_the_queue_goes_back) {
  Bench bench;
  // The running firmware has the same trouble. It is confirmed, so it stays.
  hostPartitionTable().hasOutbox = false;
  hostPartitionTable().canClaimOutbox = false;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.lastStop() == ChipStop::Rollback; }));
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().running);
}

APP_TEST(test_app_refuses_a_damaged_image) {
  Bench bench;
  bench.offerUpdate();
  bench.pc.damageImage(12345);
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kUpdateFailedCode); }));
  TEST_ASSERT_EQUAL_INT(1, bench.boots());
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().next);
  EXPECT_TEXT("installing failed", bench.pc.updateStates());

  // The scanner goes on working.
  bench.press('C');
  bench.scanAndPress("1234", "A");
  bench.run(20000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_never_offers_firmware_with_a_wrong_signature) {
  Bench bench;
  bench.offerUpdate();
  bench.pc.damageHeader(300);
  bench.powerOnAndConnect();
  bench.openUpdate();
  TEST_ASSERT_FALSE(bench.everShowed("Install update?"));
  TEST_ASSERT_TRUE(bench.shows(kUpdateFailedCode));
}

APP_TEST(test_app_power_cut_during_an_update_keeps_the_old_firmware_and_the_scans) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.pcRunning(false);
  bench.run(2000);
  bench.scanAndPress("1234", "A");
  bench.run(4000);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 0; });
  bench.pcRunning(true);
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return hostFirmwareSlots().slots[1].image.size() > 8000; }));
  bench.cutPower();
  bench.powerOnAndConnect();
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().running);
  EXPECT_TEXT("1234:+1", bench.queue());
}

APP_TEST(test_app_an_update_that_loses_wifi_gives_the_scanner_back) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  // Wi-Fi goes away between the question and the answer.
  bench.wifi(false);
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kNoUpdateCode); }, 180000));
  bench.press('C');
  bench.scanAndPress("1234", "A");
  EXPECT_TEXT("1234:+1", bench.queue());

  bench.wifi(true);
  bench.run(40000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_an_update_that_waits_for_wifi_can_be_cancelled) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.wifi(false);
  bench.press('A');
  bench.run(5000);
  bench.press('C');
  bench.scanAndPress("1234", "A");
  EXPECT_TEXT("1234:+1", bench.queue());
}

APP_TEST(test_app_wifi_lost_in_the_middle_of_a_download_gives_the_scanner_back) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.later(100, [&] { bench.wifi(false); });
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kUpdateFailedCode); }, 180000));
  bench.press('C');
  bench.scanAndPress("1234", "A");
  EXPECT_TEXT("1234:+1", bench.queue());
}
