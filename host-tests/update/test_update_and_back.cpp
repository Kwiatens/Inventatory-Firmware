// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// An older version is replaced by this one, and comes back. Both are the real code, on the same flash.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "host_firmware_slots.h"

using State = HostFirmwareSlots::State;

namespace {

constexpr char kOld[] = "libfirmware-old.so";
constexpr char kNew[] = "libfirmware.so";

std::string running() { return hostFirmwareSlots().slots[hostFirmwareSlots().running].library; }

// The older version runs, is paired, and has been used: a setting is changed and three scans wait. The PC is there
// for the update, but takes no scan until pcTakesScans().
void startWithOldVersion(Bench& bench) {
  hostFirmwareSlots().slots[0].library = kOld;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  for (const char key : std::string("C211ACCC")) bench.press(key);
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "5B");
  bench.scanAndPress("0003", "25A");
  EXPECT_TEXT("0001:+1 0002:-5 0003:+25", bench.queue());
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 0; });
  bench.pcRunning(true);
}

void pcTakesScans(Bench& bench) {
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 4; });
}

// Installs a version the way the owner does: '*' and D, then A.
void install(Bench& bench, const char* library) {
  hostFirmwareSlots().offeredLibrary = library;
  bench.offerUpdate();
  bench.run(15000);
  const int boots = bench.boots();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() > boots; }));
  EXPECT_TEXT(library, running());
}

// Paired, connected, and every scan counted once.
void expectWorkingScanner(Bench& bench, const std::string& stock) {
  pcTakesScans(bench);
  bench.run(40000);
  EXPECT_TEXT(stock, bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  TEST_ASSERT_EQUAL_INT(0, bench.pc.refusals());
  for (const char key : std::string("C21")) bench.press(key);
  TEST_ASSERT_TRUE(bench.shows("Contrast  44"));
  for (const char key : std::string("CC")) bench.press(key);
}

}  // namespace

APP_TEST(test_update_keeps_scans_pairing_and_settings) {
  Bench bench;
  startWithOldVersion(bench);
  const auto ids = bench.queuedIds();
  install(bench, kNew);
  bench.run(40000);
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[1].state == State::Valid);
  TEST_ASSERT_TRUE(ids == bench.queuedIds());
  expectWorkingScanner(bench, "0001:+1 0002:-5 0003:+25");
}

// The power goes before the new version is confirmed, so the older one starts again.
APP_TEST(test_update_that_is_not_confirmed_gives_the_old_version_its_scans_back) {
  Bench bench;
  startWithOldVersion(bench);
  install(bench, kNew);
  bench.run(10000);
  bench.cutPower();
  bench.powerOnAndConnect();
  EXPECT_TEXT(kOld, running());
  bench.scanAndPress("0004", "A");
  expectWorkingScanner(bench, "0001:+1 0002:-5 0003:+25 0004:+1");
}

// The owner does not like the new version and installs the older one again, with scans of both waiting.
APP_TEST(test_going_back_to_the_old_version_and_forward_again_counts_every_scan_once) {
  Bench bench;
  startWithOldVersion(bench);
  install(bench, kNew);
  bench.run(40000);
  bench.scanAndPress("0004", "A");
  install(bench, kOld);
  bench.run(40000);
  bench.scanAndPress("0005", "A");
  install(bench, kNew);
  bench.run(40000);
  bench.scanAndPress("0006", "A");
  expectWorkingScanner(bench, "0001:+1 0002:-5 0003:+25 0004:+1 0005:+1 0006:+1");
}

// The first start of the new version writes to flash. The power goes before each of those writes in turn.
APP_TEST(test_power_cut_at_every_write_of_the_first_start_loses_no_scan) {
  for (long long write = 0;; ++write) {
    Bench bench;
    startWithOldVersion(bench);
    install(bench, kNew);
    host_nvs::faults().stopChipAfterWrites = write;
    bench.run(40000);
    const bool cut = !bench.isOn();
    host_nvs::reboot();
    if (cut) bench.powerOnAndConnect();
    expectWorkingScanner(bench, "0001:+1 0002:-5 0003:+25");
    if (!cut) return;
  }
}

// A full queue moves too. 0.2.5 and later hold 128 scans, older versions 16.
APP_TEST(test_update_with_a_full_queue_keeps_every_scan) {
  Bench bench;
  hostFirmwareSlots().slots[0].library = kOld;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  for (int code = 1000; !bench.shows(inventatory_scan::kQueueFullCode); ++code) {
    TEST_ASSERT_LESS_THAN_INT(1200, code);
    bench.scanAndPress(std::to_string(code), "A");
  }
  bench.press('C');
  const std::size_t waiting = bench.queued();
  const auto ids = bench.queuedIds();
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(16, waiting);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 0; });
  bench.pcRunning(true);
  install(bench, kNew);
  bench.run(40000);
  TEST_ASSERT_TRUE(ids == bench.queuedIds());
  pcTakesScans(bench);
  bench.run(200000);
  TEST_ASSERT_EQUAL_UINT32(waiting, bench.pc.bookings().size());
  TEST_ASSERT_EQUAL_UINT32(0, bench.queued());
}
