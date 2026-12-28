// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Flash that fails at any step, once or for good. Each test repeats one job at the bench and moves the failure one
// access further every time, until a whole run needs no more. After a restart with good flash, what the screen
// said must be true.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "host_firmware_slots.h"

#include <string>

using namespace inventatory_scan;

namespace {

// One way for flash to fail, beginning at a chosen access.
class FailingFlash {
 public:
  using Fault = host_nvs::Shared<long long> host_nvs::Faults::*;

  FailingFlash(Fault fault, bool ofReads, long long good) : fault_(fault), ofReads_(ofReads), good_(good) {}

  void start() {
    before_ = accesses();
    host_nvs::faults().*fault_ = good_;
  }
  // The power goes. After that flash works again.
  void stop(Bench& bench) {
    happened_ = accesses() - before_ > good_;
    bench.cutPower();
    host_nvs::reboot();
  }
  // False when the job was over before anything failed.
  bool happened() const { return happened_; }

 private:
  long long accesses() const { return ofReads_ ? host_nvs::reads() : host_nvs::writes(); }

  Fault fault_;
  bool ofReads_;
  long long good_;
  long long before_ = 0;
  bool happened_ = false;
};

// Repeats the job with every kind of failure at access 0, 1, 2 and so on, until a whole run needs no more.
void failEveryAccess(void (*job)(FailingFlash&)) {
  using host_nvs::Faults;
  int failures = 0;
  const auto repeat = [&](FailingFlash::Fault fault, bool ofReads) {
    bool happened = true;
    for (long long good = 0; happened; ++good) {
      FailingFlash flash(fault, ofReads, good);
      job(flash);
      happened = flash.happened();
      failures += happened ? 1 : 0;
    }
  };
  for (const auto fault : {&Faults::failOneWriteAfter, &Faults::writesBeforePowerCut, &Faults::losePageAtWrite,
                           &Faults::lateWriteAfter}) {
    repeat(fault, false);
  }
  for (const auto fault : {&Faults::failOneReadAfter, &Faults::failReadsAfter, &Faults::losePageAtRead}) {
    repeat(fault, true);
  }
  TEST_ASSERT_GREATER_THAN_MESSAGE(0, failures, "the job never touched flash");
}

// Scans a code without a PC and presses A. True when the screen said that it is stored.
bool scanSaysStored(Bench& bench, const std::string& code) {
  bench.forgetScreens();
  bench.scanAndPress(code, "A");
  if (bench.everShowedAmount(1, "Code " + code)) return true;
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  bench.press('C');
  return false;
}

void queueTwoScansOffline(Bench& bench) {
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "5B");
}

// A start with good flash and the PC there.
void startAndSync(Bench& bench) {
  bench.pcRunning(true);
  bench.powerOnAndConnect();
  bench.run(20000);
}

void expectBothScansBookedOnce(Bench& bench) {
  EXPECT_TEXT("0001:+1 0002:-5", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
}

constexpr char kNewToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";

// Pairs when the scanner asks for it. It must either ask or reach the PC.
void waitForThePcOrPair(Bench& bench) {
  const int before = bench.pc.requests();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pair this scanner") || bench.pc.requests() > before; }));
  if (bench.shows("Pair this scanner")) TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > before; }));
  bench.run(20000);
}

void pairIfAsked(Bench& bench) {
  bench.powerOn();
  waitForThePcOrPair(bench);
}

// A version that was just installed starts for the first time. It may stay or go back: the scans and the pairing are
// there both times.
void startNewVersion(Bench& bench) {
  queueTwoScansOffline(bench);
  bench.cutPower();
  auto& slots = hostFirmwareSlots();
  slots.slots[1].state = HostFirmwareSlots::State::Valid;
  slots.slots[slots.running].state = HostFirmwareSlots::State::New;
}

}  // namespace

APP_TEST(test_app_failing_flash_while_scanning_keeps_every_scan_called_stored_and_no_other) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    std::string stored;
    flash.start();
    for (const char* code : {"0001", "0002", "0003"}) {
      if (scanSaysStored(bench, code)) stored += (stored.empty() ? "" : " ") + std::string(code) + ":+1";
    }
    flash.stop(bench);
    startAndSync(bench);
    EXPECT_TEXT(stored, bench.pc.stock());
  });
}

APP_TEST(test_app_failing_flash_while_scans_are_handed_over_counts_each_once) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.pcRunning(true);
    flash.start();
    bench.run(15000);
    flash.stop(bench);
    startAndSync(bench);
    expectBothScansBookedOnce(bench);
  });
}

APP_TEST(test_app_failing_flash_at_the_start_keeps_the_scans_and_the_pairing) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.cutPower();
    bench.pcRunning(true);
    flash.start();
    bench.powerOn();
    bench.run(15000);
    flash.stop(bench);
    startAndSync(bench);
    expectBothScansBookedOnce(bench);
  });
}

// The first record is damaged. Only that one may be given up, whatever fails during the repair. The other one keeps
// its number, which begins with the name that the scanner had then.
APP_TEST(test_app_failing_flash_during_a_repair_loses_no_readable_scan) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.cutPower();
    auto& queue = host_nvs::storage()["outbox/inv_outbox"];
    queue["e0"].resize(10);
    const std::string oldName = "SCANNER-OLD";
    queue["device"].assign(oldName.c_str(), oldName.c_str() + oldName.size() + 1);
    bench.powerOnAndConnect();
    bench.press('C');
    bench.press('3');
    TEST_ASSERT_TRUE(bench.shows("Readable ones are kept"));
    flash.start();
    bench.press('A');
    flash.stop(bench);
    bench.powerOnAndConnect();
    if (bench.shows(kQueueUnreadableCode)) {
      bench.press('C');
      bench.press('3');
      bench.press('A');
    }
    bench.cutPower();
    startAndSync(bench);
    EXPECT_TEXT("0002:-5", bench.pc.stock());
    EXPECT_TEXT("", bench.queue());
    TEST_ASSERT_EQUAL_UINT32(0, bench.pc.bookings().front().eventId.find(oldName));
  });
}

// The message would send the owner into a repair of scans that are all there.
APP_TEST(test_app_one_failed_read_at_power_on_does_not_ask_for_a_repair) {
  for (long long good = 0;; ++good) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.cutPower();
    bench.forgetScreens();
    const auto before = host_nvs::reads();
    host_nvs::faults().losePageAtRead = good;
    bench.powerOn();
    bench.run(5000);
    TEST_ASSERT_FALSE(bench.everShowed(kQueueUnreadableCode));
    if (host_nvs::reads() - before <= good) return;
  }
}

APP_TEST(test_app_failing_flash_while_pairing_ends_paired_or_asks_again) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.cutPower();
    bench.unpair();
    bench.pcRunning(true);
    bench.powerOn();
    bench.run(1000);
    flash.start();
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(15000);
    flash.stop(bench);
    pairIfAsked(bench);
    expectBothScansBookedOnce(bench);
  });
}

APP_TEST(test_app_failing_flash_while_the_old_pairing_is_erased_keeps_the_scans) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.hold("#", 2500);
    TEST_ASSERT_TRUE(bench.shows("Pair with new PC?"));
    flash.start();
    bench.press('A');
    bench.run(10000);
    flash.stop(bench);
    bench.pcRunning(true);
    pairIfAsked(bench);
    expectBothScansBookedOnce(bench);
  });
}

// While flash does not answer, every write to "nvs" could take its last free page, and the next start would find nothing in
// it. An update is confirmed, all settings change, the battery drains, and the owner wants another pairing.
APP_TEST(test_app_writes_nothing_while_flash_does_not_answer) {
  Bench bench;
  startNewVersion(bench);
  bench.powerOn();
  bench.run(5000);
  host_nvs::losePage("nvs", true);
  bench.run(60000);
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[hostFirmwareSlots().running].state == HostFirmwareSlots::State::Valid);
  for (const char key : std::string("C211AC2ACC21C21")) bench.press(key);
  for (int millivolts = 4100; millivolts > 3800; millivolts -= 75) {
    bench.batteryMillivolts(millivolts);
    bench.run(10UL * 60000UL);
  }
  TEST_ASSERT_TRUE(bench.runUntil([&] { bench.press('C'); return bench.shows("Ready to scan"); }, 5000));
  bench.hold("#", 2500);
  TEST_ASSERT_TRUE_MESSAGE(bench.shows("Pair with new PC?"), bench.screen().c_str());
  bench.press('A');
  bench.run(5000);
  TEST_ASSERT_TRUE(bench.everShowed(kPairingClearFailedCode));
  TEST_ASSERT_EQUAL_INT(0, host_nvs::writesWhileLost("nvs"));
}

// Nobody switches the scanner off after it. It says that the pairing could not be erased, and helps itself.
APP_TEST(test_app_an_erase_that_fails_once_does_not_leave_the_scanner_offline) {
  for (long long good = 0;; ++good) {
    Bench bench;
    queueTwoScansOffline(bench);
    bench.hold("#", 2500);
    TEST_ASSERT_TRUE(bench.shows("Pair with new PC?"));
    bench.forgetScreens();
    host_nvs::faults().losePageAtWrite = good;
    bench.press('A');
    bench.run(5000);
    const bool failed = bench.everShowed(kPairingClearFailedCode);
    bench.pcRunning(true);
    waitForThePcOrPair(bench);
    expectBothScansBookedOnce(bench);
    if (failed) continue;
    TEST_ASSERT_GREATER_THAN(0, good);
    return;
  }
}

// A setting is the old or the new one after the next start, and the scanner works.
APP_TEST(test_app_failing_flash_while_settings_change_leaves_a_working_scanner) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    bench.powerOnAndConnect();
    flash.start();
    for (const char key : std::string("C211AC2ACC21C21")) bench.press(key);
    flash.stop(bench);
    bench.powerOnAndConnect();
    for (const char key : std::string("C21")) bench.press(key);
    TEST_ASSERT_TRUE(bench.shows("Contrast  44") || bench.shows("Contrast  45"));
    TEST_ASSERT_TRUE(bench.shows("Backlight  Off") || bench.shows("Backlight  On"));
    bench.scanAndPress("0001", "A");
    bench.run(5000);
    EXPECT_TEXT("0001:+1", bench.pc.stock());
  });
}

bool showedGoodBattery(const Bench& bench) {
  return bench.everShowed("\n86%\n") || bench.everShowed("\n87%\n") || bench.everShowed("\n88%\n");
}

// The cell stays at 87 %. What was saved at power off, or could not be, must not turn that into an empty one.
APP_TEST(test_app_failing_flash_never_makes_a_good_battery_look_empty) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    bench.powerOnAndConnect();
    flash.start();
    bench.hold("*", 5000);
    bench.run(5000);
    bench.forgetScreens();
    bench.hold("*", 5000);
    bench.run(8000);
    // Without the pairing it may ask for a new one, on a screen that has no battery.
    TEST_ASSERT_TRUE_MESSAGE(bench.isOn(), bench.screen().c_str());
    TEST_ASSERT_TRUE_MESSAGE(showedGoodBattery(bench) || bench.shows("Pair this scanner"), bench.screen().c_str());
    flash.stop(bench);
    bench.forgetScreens();
    bench.powerOnAndConnect();
    TEST_ASSERT_TRUE_MESSAGE(showedGoodBattery(bench), bench.screen().c_str());
  });
}

// The scanner comes to the charger almost empty, and from then on nothing is saved. A few minutes after power off the next
// start must not take the charge of that morning for the one of now.
APP_TEST(test_app_a_full_battery_starts_although_its_charge_was_not_saved) {
  for (const bool flashFails : {false, true}) {
    Bench bench;
    bench.batteryMillivolts(3400);
    bench.charger(true, true);
    bench.powerOnAndConnect();
    bench.run(60000);
    if (flashFails) host_nvs::losePage("nvs", false);
    bench.batteryMillivolts(4200);
    bench.run(30UL * 60000UL);
    bench.charger(false, false);
    bench.batteryMillivolts(4150);
    bench.run(60000);
    bench.hold("*", 5000);
    bench.run(5UL * 60000UL);
    TEST_ASSERT_FALSE(bench.isOn());
    bench.forgetScreens();
    bench.hold("*", 100);
    bench.run(8000);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("Charge to power on"), flashFails ? "flash failed" : "flash is good");
    TEST_ASSERT_TRUE(bench.isOn());
  }
}

APP_TEST(test_app_failing_flash_at_the_first_start_of_an_update_keeps_the_scans_and_the_pairing) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    startNewVersion(bench);
    flash.start();
    bench.powerOn();
    bench.run(8000);
    flash.stop(bench);
    startAndSync(bench);
    // Nothing confirmed it, so the other version runs again.
    TEST_ASSERT_EQUAL_INT(1, hostFirmwareSlots().running);
    expectBothScansBookedOnce(bench);
  });
}

APP_TEST(test_app_failing_flash_while_an_update_is_confirmed_keeps_the_scans_and_the_pairing) {
  failEveryAccess([](FailingFlash& flash) {
    Bench bench;
    startNewVersion(bench);
    bench.powerOn();
    bench.run(29000);
    flash.start();
    // Long enough for the next try to reach the PC, which reads the waiting scans.
    bench.run(7000);
    flash.stop(bench);
    startAndSync(bench);
    expectBothScansBookedOnce(bench);
  });
}

// One page lost while the scanner runs must not stop the queue until the next start.
APP_TEST(test_app_the_queue_goes_on_after_flash_failed_once) {
  Bench bench;
  queueTwoScansOffline(bench);
  host_nvs::losePage("outbox", false);
  bench.pcRunning(true);
  bench.run(20000);
  expectBothScansBookedOnce(bench);

  // It failed before this scan, so the scan itself is stored.
  host_nvs::losePage("outbox", true);
  bench.scanAndPress("0003", "A");
  TEST_ASSERT_FALSE(bench.shows(kScanNotSavedCode));

  // And now during one.
  host_nvs::faults().losePageAtWrite = 0;
  bench.scanAndPress("0004", "A");
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  bench.press('C');
  // The module reads the same label again after two seconds.
  bench.run(2000);
  bench.scanAndPress("0004", "A");
  bench.run(20000);
  EXPECT_TEXT("0001:+1 0002:-5 0003:+1 0004:+1", bench.pc.stock());
}

// The battery state shares its flash with the request number. A scanner that cannot save the number goes on without.
APP_TEST(test_app_scans_are_sent_although_the_request_number_cannot_be_saved) {
  Bench bench;
  bench.powerOnAndConnect();
  host_nvs::losePage("nvs", true);
  // More requests than one reserved block.
  const auto before = bench.pc.lastCounter();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.lastCounter() > before + 40; }, 600000));
  bench.scanAndPress("0001", "A");
  bench.run(20000);
  EXPECT_TEXT("0001:+1", bench.pc.stock());
  bench.cutPower();
  bench.powerOnAndConnect();
  bench.scanAndPress("0002", "A");
  bench.run(20000);
  EXPECT_TEXT("0001:+1 0002:+1", bench.pc.stock());
}

// One failed write can take the header away. The scans are still there and know their numbers.
APP_TEST(test_app_scans_are_sent_although_the_header_of_the_queue_is_gone) {
  Bench bench;
  queueTwoScansOffline(bench);
  bench.cutPower();
  host_nvs::storage()["outbox/inv_outbox"].erase("hdr");
  bench.pcRunning(true);
  bench.powerOnAndConnect();
  bench.run(20000);
  expectBothScansBookedOnce(bench);
  TEST_ASSERT_FALSE(bench.everShowed(kQueueUnreadableCode));
}

// The scans are gone too, and something else says that there was a queue. A repair cannot keep what it cannot find,
// so it must not promise to.
APP_TEST(test_app_a_queue_without_header_and_scans_is_not_taken_for_a_new_one) {
  Bench bench;
  queueTwoScansOffline(bench);
  bench.cutPower();
  for (const char* const key : {"hdr", "e0", "e1"}) host_nvs::storage()["outbox/inv_outbox"].erase(key);
  bench.powerOnAndConnect();
  TEST_ASSERT_TRUE(bench.shows(kQueueUnreadableCode));
  bench.scanAndPress("0003", "A");
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  bench.press('C');
  bench.press('C');
  bench.press('3');
  TEST_ASSERT_TRUE(bench.shows("Repair scan queue?"));
  TEST_ASSERT_FALSE(bench.shows("Readable ones are kept"));
}

// The place of the queue does not open at the start, and does a little later.
APP_TEST(test_app_a_queue_that_opens_late_is_sent_without_a_restart) {
  Bench bench;
  queueTwoScansOffline(bench);
  bench.cutPower();
  bench.pcRunning(true);
  host_nvs::faults().failNamedPartitions = true;
  bench.powerOnAndConnect();
  host_nvs::faults().failNamedPartitions = false;
  bench.run(20000);
  expectBothScansBookedOnce(bench);
}
