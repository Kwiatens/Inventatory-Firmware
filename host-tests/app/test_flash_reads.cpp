// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Flash that fails now and then. The firmware cannot tell a failed read from a missing key, so a single one
// must change nothing: not the pairing, not the waiting scans, not the id they were made under.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "storage/outbox_store.h"

using namespace inventatory_scan;

namespace {

// Two scans wait. They were made before this scanner got its present device id.
void queueUnderAnotherId(Bench& bench) {
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "5B");
  bench.cutPower();
  Preferences prefs;
  prefs.begin("inv_outbox", false, kOutboxPartition);
  prefs.putString("device", "R1-BEFORE");
  host_nvs::reboot();
  bench.pcRunning(true);
}

void expectBothScansBookedOnce(const Bench& bench, long long read) {
  EXPECT_TEXT("0001:+1 0002:-5", bench.pc.stock());
  for (const auto& booking : bench.pc.bookings()) {
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(0, booking.eventId.find("R1-BEFORE-"),
                                     ("sent under a new id after failed read " + std::to_string(read)).c_str());
  }
}

}  // namespace

APP_TEST(test_app_one_failed_read_changes_nothing) {
  for (long long read = 0;; ++read) {
    Bench bench;
    queueUnderAnotherId(bench);
    host_nvs::faults().failOneReadAfter = read;
    bench.powerOnAndConnect();
    const auto readsWhileStarting = host_nvs::reads();
    const std::string which = "failed read " + std::to_string(read);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("Pair this scanner"), which.c_str());
    // It may ask for a repair. Doing so must not cost a scan.
    if (bench.shows(kQueueUnreadableCode)) {
      bench.press('C');
      bench.press('3');
      bench.press('A');
    }
    bench.run(20000);
    expectBothScansBookedOnce(bench, read);
    if (read > readsWhileStarting) return;
  }
}

// The real NVS gives up the whole page then. What was read by that time must be right, and the next start finds all.
APP_TEST(test_app_a_page_lost_at_the_start_is_back_after_a_restart) {
  for (long long read = 0;; ++read) {
    Bench bench;
    queueUnderAnotherId(bench);
    host_nvs::faults().losePageAtRead = read;
    bench.powerOnAndConnect();
    const auto readsWhileStarting = host_nvs::reads();
    const std::string which = "failed read " + std::to_string(read);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("Pair this scanner"), which.c_str());
    TEST_ASSERT_FALSE_MESSAGE(bench.shows(kQueueUnreadableCode), which.c_str());
    bench.run(20000);
    bench.cutPower();
    bench.powerOnAndConnect();
    bench.run(20000);
    expectBothScansBookedOnce(bench, read);
    if (read > readsWhileStarting) return;
  }
}

// The same while the repair itself reads the queue, which really has a damaged record.
APP_TEST(test_app_one_failed_read_during_a_repair_loses_no_readable_scan) {
  for (long long read = 0;; ++read) {
    Bench bench;
    queueUnderAnotherId(bench);
    host_nvs::storage()["outbox/inv_outbox"]["e0"].resize(10);
    bench.powerOn();
    bench.run(5000);
    TEST_ASSERT_TRUE(bench.shows(kQueueUnreadableCode));
    bench.press('C');
    bench.press('3');
    const auto readsBefore = host_nvs::reads();
    host_nvs::faults().failOneReadAfter = read;
    bench.press('A');
    const bool all = read > host_nvs::reads() - readsBefore;
    host_nvs::faults() = {};
    bench.run(20000);
    EXPECT_TEXT("0002:-5", bench.pc.stock());
    TEST_ASSERT_EQUAL_UINT32(0, bench.pc.bookings().at(0).eventId.find("R1-BEFORE-"));
    if (all) return;
  }
}

APP_TEST(test_app_one_failed_read_while_pairing_does_not_ask_to_pair_again) {
  constexpr char newToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";
  for (long long read = 0;; ++read) {
    Bench bench;
    bench.unpair();
    bench.powerOn();
    bench.run(1000);
    host_nvs::reboot();
    host_nvs::faults().failOneReadAfter = read;
    TEST_ASSERT_TRUE(bench.pairFromPc(newToken));
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
    TEST_ASSERT_EQUAL_INT(1, bench.boots());
    if (read > host_nvs::reads()) return;
  }
}

// The PC refuses a request number it has seen. A number that starts again from zero would be refused for ever.
APP_TEST(test_app_one_failed_read_does_not_reset_the_request_number) {
  for (long long read = 0;; ++read) {
    Bench bench;
    bench.powerOnAndConnect();
    // More requests than one reserved block.
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.lastCounter() > 40; }, 600000));
    bench.cutPower();
    host_nvs::reboot();
    host_nvs::faults().failOneReadAfter = read;
    bench.powerOnAndConnect();
    const auto readsWhileStarting = host_nvs::reads();
    bench.scanAndPress("1234", "A");
    bench.run(15000);
    EXPECT_TEXT("1234:+1", bench.pc.stock());
    TEST_ASSERT_EQUAL_INT(0, bench.pc.refusals());
    if (read > readsWhileStarting) return;
  }
}
