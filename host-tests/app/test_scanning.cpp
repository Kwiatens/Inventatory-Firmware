// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// From a label to a change of stock: no scan may get lost, and none may count twice.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"

using namespace inventatory_scan;

APP_TEST(test_app_a_adds_and_b_removes) {
  Bench bench;
  bench.pc.nameItem("1234", "RES 10K");
  bench.powerOnAndConnect();

  bench.scan("1234");
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.shows("RES 10K"));
  bench.press('5');
  bench.press('A');
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.everShowedAmount(5, "RES 10K"));
  bench.scanAndPress("0042", "2B");
  bench.run(3000);

  EXPECT_TEXT("1234:+5 0042:-2", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

APP_TEST(test_app_scans_without_the_pc_arrive_later_in_order) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "3A");
  bench.scanAndPress("0003", "B");
  bench.scanAndPress("0004", "12A");
  bench.scanAndPress("0005", "A");
  EXPECT_TEXT("0001:+1 0002:+3 0003:-1 0004:+12 0005:+1", bench.queue());
  bench.cutPower();

  bench.pcRunning(true);
  bench.powerOnAndConnect();
  bench.run(30000);

  EXPECT_TEXT("0001:+1 0002:+3 0003:-1 0004:+12 0005:+1", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

// A scan takes several writes. The power goes away before each of them in turn, and after a restart the
// scan is stored exactly when the screen said so.
APP_TEST(test_app_power_cut_while_a_scan_is_stored) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.scanAndPress("0001", "A");
    bench.scan("0002");
    bench.forgetScreens();
    host_nvs::faults().stopChipAfterWrites = write;
    bench.press('A');
    const bool cut = !bench.isOn();
    const bool saidStored = bench.everShowedAmount(1, "Code 0002");
    if (!cut) bench.cutPower();
    host_nvs::reboot();
    bench.powerOnAndConnect();

    if (saidStored) EXPECT_TEXT("0001:+1 0002:+1", bench.queue());
    bench.scanAndPress("0003", "A");
    bench.pcRunning(true);
    bench.run(20000);
    EXPECT_TEXT("", bench.queue());
    const auto stock = bench.pc.stock();
    TEST_ASSERT_TRUE(stock == "0001:+1 0002:+1 0003:+1" || (!saidStored && stock == "0001:+1 0003:+1"));
    if (!cut) {
      TEST_ASSERT_TRUE(saidStored);
      // At least the record and the header.
      TEST_ASSERT_GREATER_OR_EQUAL(2, write);
      return;
    }
  }
}

// The same while the PC takes three scans: each counts once, whatever the moment.
APP_TEST(test_app_power_cut_while_scans_are_handed_over) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.scanAndPress("0001", "A");
    bench.scanAndPress("0002", "2A");
    bench.scanAndPress("0003", "B");
    bench.pcRunning(true);
    host_nvs::faults().stopChipAfterWrites = write;
    bench.run(20000);
    const bool cut = !bench.isOn();
    if (cut) {
      host_nvs::reboot();
      bench.powerOnAndConnect();
      bench.run(20000);
    }

    EXPECT_TEXT("0001:+1 0002:+2 0003:-1", bench.pc.stock());
    EXPECT_TEXT("", bench.queue());
    if (!cut) return;
  }
}

APP_TEST(test_app_a_scan_that_cannot_be_saved_is_refused) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.scan("1234");
    bench.forgetScreens();
    const auto writesBefore = host_nvs::writes();
    host_nvs::faults().failOneWriteAfter = write;
    bench.press('A');
    const bool failed = host_nvs::writes() - writesBefore > write;
    if (!failed) {
      TEST_ASSERT_GREATER_OR_EQUAL(2, write);
      EXPECT_TEXT("1234:+1", bench.queue());
      return;
    }
    TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
    TEST_ASSERT_FALSE(bench.everShowedAmount(1, "Code 1234"));
    EXPECT_TEXT("", bench.queue());
  }
}

APP_TEST(test_app_a_lost_answer_does_not_count_a_scan_twice) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = true; });
  bench.scanAndPress("1234", "7A");
  bench.run(20000);
  EXPECT_TEXT("1234:+7", bench.queue());

  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = false; });
  bench.run(20000);
  EXPECT_TEXT("1234:+7", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

APP_TEST(test_app_a_scan_stays_until_the_pc_takes_exactly_that_one) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.acceptInstead = "Inventatory-SCANNER-R1-999"; });
  bench.scanAndPress("1234", "A");
  bench.run(4000);
  EXPECT_TEXT("1234:+1", bench.queue());

  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.acceptInstead.clear();
    pc.answerAnotherRequest = true;
  });
  bench.run(4000);
  EXPECT_TEXT("1234:+1", bench.queue());
}

APP_TEST(test_app_the_pc_may_take_only_the_first_scans) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  for (const char* code : {"0001", "0002", "0003"}) bench.scanAndPress(code, "A");
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.scansPerRequest = 1;
    pc.delayBooking = true;
  });
  bench.pcRunning(true);
  const int before = bench.pc.requests();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() == before + 1; }));
  bench.run(100);
  EXPECT_TEXT("0002:+1 0003:+1", bench.queue());
}

APP_TEST(test_app_a_full_queue_refuses_the_next_scan_and_keeps_the_others) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  std::string expected;
  for (int number = 1001; number <= 1128; ++number) {
    const auto code = std::to_string(number);
    bench.scanAndPress(code, "A");
    expected += (expected.empty() ? "" : " ") + code + ":+1";
  }
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Memory full"); }, 5000));
  bench.forgetScreens();
  bench.scanAndPress("9999", "A");
  TEST_ASSERT_TRUE(bench.shows(kQueueFullCode));
  TEST_ASSERT_FALSE(bench.everShowedAmount(1, "Code 9999"));
  bench.press('C');

  bench.pcRunning(true);
  bench.run(120000);
  EXPECT_TEXT(expected, bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

APP_TEST(test_app_a_failure_is_confirmed_only_after_it_was_on_the_screen) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.failCode = "1234";
    pc.delayBooking = true;
  });
  bench.scanAndPress("1234", "B");
  // The next label is already on the screen when the PC reports the failure.
  bench.scan("0042");
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = false; });
  bench.run(10000);
  TEST_ASSERT_FALSE(bench.everShowed("Not enough stock"));
  TEST_ASSERT_TRUE(bench.pc.confirmedResults().empty());

  bench.press('C');
  bench.run(5000);
  TEST_ASSERT_TRUE(bench.shows("Not enough stock"));
  TEST_ASSERT_EQUAL_UINT32(1, bench.pc.confirmedResults().size());
}

APP_TEST(test_app_a_supplier_bag_is_only_added) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scan("QTY:5 PN:0ZCM0010FF2G PO:34115735/9 MFR:BELFUSE MPN:0ZCM0010FF2G");
  bench.press('B');
  bench.run(3000);
  EXPECT_TEXT("", bench.pc.stock());
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("PN:0ZCM0010FF2G MPN:0ZCM0010FF2G:+5", bench.pc.stock());
  TEST_ASSERT_EQUAL_STRING("inventory.receive", bench.pc.bookings().at(0).type.c_str());
}

APP_TEST(test_app_a_cut_label_never_becomes_a_code) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.sendFromModule("12");
  bench.run(200);
  bench.sendFromModule("34\r\n");
  bench.run(500);
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
  bench.scan("5678");
  TEST_ASSERT_TRUE(bench.shows("Code 5678"));
}

// Two scans wait, and the PC refuses the first until the scanner calls it stuck.
static void openDiscardQuestion(Bench& bench) {
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.refuseWith = 500; });
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "A");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kSyncBlockedCode); }));
  bench.press('C');
  bench.press('3');
  TEST_ASSERT_TRUE(bench.shows("Skip stuck scan?"));
}

APP_TEST(test_app_discard_removes_the_stuck_scan_and_no_other) {
  Bench bench;
  openDiscardQuestion(bench);
  bench.press('A');
  EXPECT_TEXT("0002:+1", bench.queue());
  bench.pc.set([](FakePc::Behaviour& pc) { pc.refuseWith = 0; });
  bench.run(10000);
  EXPECT_TEXT("0002:+1", bench.pc.stock());
}

APP_TEST(test_app_discard_leaves_the_next_scan_when_the_pc_took_the_stuck_one) {
  Bench bench;
  openDiscardQuestion(bench);
  // The question is still open when the PC takes the scan after all.
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.refuseWith = 0;
    pc.scansPerRequest = 1;
    pc.delayBooking = true;
  });
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.queue() == "0002:+1"; }));
  bench.pc.set([](FakePc::Behaviour& pc) { pc.refuseWith = 500; });
  bench.press('A');
  EXPECT_TEXT("0002:+1", bench.queue());
  TEST_ASSERT_FALSE(bench.shows(kDiscardFailedCode));

  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.refuseWith = 0;
    pc.delayBooking = false;
  });
  bench.run(10000);
  EXPECT_TEXT("0001:+1 0002:+1", bench.pc.stock());
}

APP_TEST(test_app_discard_keeps_the_scan_when_flash_cannot_be_read) {
  Bench bench;
  openDiscardQuestion(bench);
  host_nvs::faults().failReadsAfter = 0;
  bench.press('A');
  host_nvs::faults() = {};
  TEST_ASSERT_TRUE(bench.shows(kDiscardFailedCode));
  EXPECT_TEXT("0001:+1 0002:+1", bench.queue());
}
