// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Quick labels: one press prints one label, however long the printer takes.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "U8g2lib.h"
#include "hostnet.h"

using namespace inventatory_scan;

static void openQuickLabels(Bench& bench) {
  bench.pc.set([](FakePc::Behaviour& pc) { pc.quickLabels = {"Resistors", "Capacitors"}; });
  bench.powerOnAndConnect();
  bench.press('C');
  bench.press('1');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("2  Capacitors"); }, 5000));
  bench.forgetScreens();
}

APP_TEST(test_app_a_label_prints_once_while_the_printer_is_slow) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.pollsUntilPrinted = 25; });
  bench.press('2');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.everShowed("Label sent"); }, 60000));
  EXPECT_TEXT("Capacitors", bench.pc.printed());
  TEST_ASSERT_FALSE(bench.everShowed("PC offline"));
  TEST_ASSERT_FALSE(bench.everShowed("Print failed"));
}

// The bar on the left moves four times a second, and nothing else on the screen moves.
APP_TEST(test_app_draws_only_what_changed_while_a_label_prints) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.pollsUntilPrinted = 1000; });
  bench.press('1');
  bench.run(2000);
  const int before = hostPanel().pictures;
  bench.run(8000);
  TEST_ASSERT_TRUE(bench.shows("Printing label"));
  TEST_ASSERT_INT_WITHIN(1, 4 * 8, hostPanel().pictures - before);
}

APP_TEST(test_app_scans_go_through_while_a_label_prints) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "A");
  bench.cutPower();
  bench.pcRunning(true);
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.scansPerRequest = 0;
    pc.pollsUntilPrinted = 1000;
  });
  openQuickLabels(bench);
  bench.press('1');
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 4; });
  bench.run(5000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
  TEST_ASSERT_TRUE(bench.shows("Printing label"));
}

APP_TEST(test_app_a_lost_answer_does_not_print_a_label_twice) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = true; });
  bench.press('1');
  bench.run(4000);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.loseAnswers = false; });
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.everShowed("Label sent"); }, 10000));
  EXPECT_TEXT("Resistors", bench.pc.printed());
}

// The PC may have another list by now, so the old one is not offered.
APP_TEST(test_app_opening_the_labels_again_asks_the_pc_again) {
  Bench bench;
  openQuickLabels(bench);
  bench.press('C');
  bench.pc.set([](FakePc::Behaviour& pc) { pc.silent = true; });
  bench.press('C');
  bench.press('1');
  TEST_ASSERT_TRUE(bench.shows("Getting labels"));
  TEST_ASSERT_FALSE(bench.shows("Resistors"));
}

// The PC remembers every request it printed. One that looks the same after a restart would get "Label sent" and no label.
APP_TEST(test_app_the_same_label_prints_again_after_a_restart) {
  Bench bench;
  for (int start = 0; start < 2; ++start) {
    openQuickLabels(bench);
    bench.press('1');
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.everShowed("Label sent"); }, 10000));
    bench.cutPower();
  }
  EXPECT_TEXT("Resistors Resistors", bench.pc.printed());
}

// The wait counts from the last answer. A slow printer must not use up the time for a lost one.
APP_TEST(test_app_a_print_gives_up_ten_seconds_after_the_last_answer) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.pollsUntilPrinted = 1000; });
  bench.press('1');
  bench.run(15000);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.silent = true; });
  bench.run(8000);
  TEST_ASSERT_TRUE(bench.shows("Printing label"));
  bench.run(8000);
  TEST_ASSERT_TRUE(bench.shows(kPrintNoReplyCode));
}

APP_TEST(test_app_a_print_does_not_wait_longer_when_the_pc_is_off) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.pollsUntilPrinted = 1000; });
  bench.press('1');
  bench.run(5000);
  bench.pcRunning(false);
  hostNetwork().connectFailsAfterMs = 500;
  hostNetwork().mdnsTakesMs = 3000;
  // 10 s, and the search that is still running then takes 3 s.
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kPrintNoReplyCode); }, 14000));
}

APP_TEST(test_app_a_printer_that_is_done_at_once_needs_no_second_question) {
  Bench bench;
  openQuickLabels(bench);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.pollsUntilPrinted = 0; });
  bench.press('2');
  bench.run(2000);
  TEST_ASSERT_TRUE(bench.everShowed("Label sent"));
  EXPECT_TEXT("Capacitors", bench.pc.printed());
}
