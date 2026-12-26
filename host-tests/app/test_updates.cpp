// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Firmware updates: only a complete, signed image starts, and one that does not work goes away again.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "esp_partition.h"
#include "host_firmware_slots.h"

#include "../../test/firmware_package_vectors.h"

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

// One failure must not undo a version that works.
APP_TEST(test_app_an_update_stays_although_its_confirmation_failed_at_first) {
  // "w.e": the record is gone, making it again works, and confirming that one fails. "eee": the first try fails for
  // good, and the scanner tries again later.
  for (const std::string changes : {"", "e", "w", "ww", "w.e", "eee"}) {
    for (const bool powerOff : {false, true}) {
      if (powerOff && changes == "eee") continue;
      Bench bench;
      bench.offerUpdate();
      bench.powerOnAndConnect();
      bench.openUpdate();
      bench.press('A');
      TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
      hostFirmwareSlots().failRecordReads = changes.empty() ? 1 : 0;
      hostFirmwareSlots().recordChanges = changes;
      if (powerOff) {
        // This confirms too, and there is no later.
        bench.run(5000);
        bench.hold("*", 5000);
        bench.run(3000);
        TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);
      } else {
        bench.run(70000);
        bench.cutPower();
      }
      TEST_ASSERT_TRUE(hostFirmwareSlots().slots[1].state == State::Valid);
      bench.powerOn();
      TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
    }
  }
}

// The bootloader starts a new version also when it cannot write that down. Then nothing says that it runs.
APP_TEST(test_app_an_update_stays_although_its_first_start_was_not_recorded) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  hostFirmwareSlots().recordChanges = "w";
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[1].state == State::Empty);
  bench.run(70000);
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
}

// Every try erases a flash sector, so a scanner that cannot confirm must not try on every pass of the loop.
APP_TEST(test_app_an_update_that_cannot_be_confirmed_does_not_wear_out_flash) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  hostFirmwareSlots().recordChanges = std::string(1000, 'e');
  bench.run(600000);
  // Three every 30 seconds, and one by the bootloader.
  TEST_ASSERT_LESS_OR_EQUAL_INT(61, hostFirmwareSlots().recordErases);
  bench.cutPower();
  bench.powerOn();
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().running);
}

APP_TEST(test_app_an_update_needs_a_yes) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('C');
  bench.run(5000);
  bench.openUpdate();
  // Nobody answers.
  bench.run(70000);
  TEST_ASSERT_EQUAL_INT(1, bench.boots());
  EXPECT_TEXT("declined declined", bench.pc.updateStates());
  bench.scanAndPress("1234", "A");
  bench.run(5000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

// Off by hand is no failure of the new version, so it stays.
APP_TEST(test_app_power_off_right_after_an_update_keeps_it) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  bench.run(5000);
  bench.hold("*", 5000);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.lastStop() == ChipStop::DeepSleep; }, 5000));
  bench.press('*');
  TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
}

// The same for the restart that opens pairing.
APP_TEST(test_app_pairing_right_after_an_update_keeps_it) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  bench.run(5000);
  bench.hold("#", 2500);
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pair this scanner"); }, 10000));
  TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
}

APP_TEST(test_app_a_pairing_that_cannot_be_erased_right_after_an_update_keeps_it) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2; }));
  bench.run(5000);
  bench.hold("#", 2500);
  host_nvs::losePage("nvs", true);
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 3; }, 10000));
  TEST_ASSERT_TRUE(bench.everShowed(kPairingClearFailedCode));
  TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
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

// The same when the queue has its place, but does not open.
APP_TEST(test_app_an_update_goes_back_when_the_place_of_the_queue_does_not_open) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  host_nvs::faults().failNamedPartitions = true;
  hostFirmwareSlots().failRecordReads = 1;
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.lastStop() == ChipStop::Rollback; }));
  TEST_ASSERT_EQUAL_INT(0, hostFirmwareSlots().running);
}

// The new version starts on an empty battery and says so. That proves nothing about it, so it is not confirmed.
APP_TEST(test_app_an_update_that_only_refuses_to_start_goes_back) {
  Bench bench;
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.openUpdate();
  bench.batteryMillivolts(3000);
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.lastStop() == ChipStop::DeepSleep; }));
  TEST_ASSERT_EQUAL_INT(2, bench.boots());
  bench.batteryMillivolts(4000);
  bench.press('*');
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

// The number rises when a release closes a security hole. Installing the one before it would open it again.
APP_TEST(test_app_never_goes_back_behind_a_security_release) {
  Bench bench;
  Preferences prefs;
  prefs.begin("inv_ota", false);
  prefs.putUInt("min_counter", firmware_vectors::kVectorSecurityCounter + 1);
  prefs.end();
  bench.offerUpdate();
  bench.powerOnAndConnect();
  bench.hold("*D", 2000);
  bench.run(5000);
  TEST_ASSERT_TRUE(bench.everShowed(kUpdateFailedCode));
  TEST_ASSERT_FALSE(bench.everShowed("Install update?"));
  TEST_ASSERT_EQUAL_INT(1, bench.boots());
}

APP_TEST(test_app_a_low_battery_refuses_an_update) {
  Bench bench;
  bench.offerUpdate();
  bench.batteryMillivolts(3600);
  bench.powerOnAndConnect();
  bench.hold("*D", 2000);
  bench.run(5000);
  TEST_ASSERT_FALSE(bench.everShowed("Install update?"));
  TEST_ASSERT_TRUE(bench.everShowed("Charge to update"));
}

// Versions before 0.2.5 keep the queue in another place. Until the new version is confirmed it may still go back,
// and the old one must find its scans.
APP_TEST(test_app_the_old_queue_stays_until_the_update_is_confirmed) {
  Bench bench;
  struct {
    uint32_t magic = 0x48534f51UL;
    uint16_t version = 5;
    uint16_t count = 0;
    uint16_t head = 0;
    uint16_t desktopPending = 0;
    uint32_t nextSequence = 5000001UL;
  } const header;
  Preferences prefs;
  prefs.begin("inv_outbox", false);
  prefs.putBytes("hdr", &header, sizeof(header));
  prefs.putString("device", Bench::kDeviceId);
  prefs.end();
  hostFirmwareSlots().slots[0].state = State::New;

  const auto isThere = [] {
    const std::lock_guard<std::recursive_mutex> guard(host_nvs::lock());
    return host_nvs::storage()["inv_outbox"].count("hdr") == 1;
  };
  // The first try to confirm it, after 30 seconds, fails.
  hostFirmwareSlots().recordChanges = ".eee";
  bench.powerOnAndConnect();
  bench.run(45000);
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[0].state == State::PendingVerify);
  TEST_ASSERT_TRUE(isThere());
  bench.run(30000);
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[0].state == State::Valid);
  TEST_ASSERT_FALSE(isThere());
}
