// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// From a label to a change of stock: no scan may get lost, and none may count twice.
#include "app_test.h"
#include "bench.h"

#include "InventatoryScanErrorCodes.h"
#include "WiFi.h"
#include "esp_partition.h"
#include "hostnet.h"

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

APP_TEST(test_app_finds_the_pc_as_soon_as_wifi_is_there) {
  Bench bench;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 1500));
}

// On a wide channel the scanner can lose 4 of 10 packets, even next to the router.
APP_TEST(test_app_always_joins_wifi_on_a_narrow_channel) {
  Bench bench;
  bench.powerOnAndConnect();
  TEST_ASSERT_FALSE(WiFi.wideChannelAtJoin());
  for (const char* pause : {"D", "*"}) {
    const int joins = WiFi.joinAttempts();
    bench.hold(pause, pause[0] == 'D' ? 2300 : 5000);
    bench.run(5000);
    if (bench.isOn()) {
      bench.hold("D", 2300);
    } else {
      bench.powerOn();
    }
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 10000));
    TEST_ASSERT_GREATER_THAN(joins, WiFi.joinAttempts());
    TEST_ASSERT_FALSE(WiFi.wideChannelAtJoin());
  }
}

// On bad Wi-Fi the scanner can miss every packet for a few seconds.
APP_TEST(test_app_reaches_the_pc_as_soon_as_wifi_works) {
  for (const int lost : {1, 3, 6}) {
    Bench bench;
    hostNetwork().mdnsTakesMs = 3000;
    hostNetwork().lostConnects = lost;
    bench.powerOn();
    const unsigned long limit = 1500 + 500UL * lost + 1000;
    TEST_ASSERT_TRUE_MESSAGE(bench.runUntil([&] { return bench.shows("PC connected"); }, limit),
                             std::to_string(lost).c_str());
    TEST_ASSERT_EQUAL_INT(1, hostNetwork().mdnsQueries);
  }
}

// A PC with Docker or a VPN has more addresses than the one that works.
APP_TEST(test_app_tries_every_address_of_the_pc) {
  for (const std::size_t dead : {1U, 3U, 7U}) {
    Bench bench;
    hostNetwork().mdnsTakesMs = 3000;
    for (std::size_t index = 0; index < dead; ++index) {
      hostNetwork().moreAddresses.emplace_back(172, 17, 0, static_cast<uint8_t>(1 + index));
    }
    hostNetwork().deadAddresses = hostNetwork().moreAddresses;
    bench.powerOn();
    TEST_ASSERT_TRUE_MESSAGE(bench.runUntil([&] { return bench.shows("PC connected"); }, 1500 + 600UL * dead),
                             std::to_string(dead).c_str());

    // Now it knows the right one.
    bench.scanAndPress("1234", "A");
    bench.run(500);
    EXPECT_TEXT("1234:+1", bench.pc.stock());
  }
}

// Every try keeps the radio awake, and a firewall can block the PC for as long as the scanner is on.
APP_TEST(test_app_asks_a_silent_pc_less_often_after_a_while) {
  NEEDS_THE_LOG();
  const auto failures = [] {
    const std::string log = hostBoard().logText();
    std::size_t count = 0;
    for (auto at = log.find("TCP connect failed"); at != std::string::npos; at = log.find("TCP connect failed", at + 1)) ++count;
    return count;
  };
  for (const bool scansWait : {false, true}) {
    Bench bench;
    hostNetwork().connectSucceeds = false;
    bench.powerOn();
    bench.run(3000);
    if (scansWait) bench.scanAndPress("1234", "A");
    bench.run(30000);
    const auto before = failures();
    TEST_ASSERT_GREATER_THAN(5, before);
    bench.run(60000);
    TEST_ASSERT_INT_WITHIN(3, 9, static_cast<int>(failures() - before));
  }
}

// It searches for 3 s, and then it rests for 3 s.
APP_TEST(test_app_every_try_looks_for_a_pc_that_is_off) {
  Bench bench;
  bench.pcRunning(false);
  hostNetwork().mdnsTakesMs = 3000;
  bench.powerOn();
  bench.run(30000);
  const int before = hostNetwork().mdnsQueries;
  bench.run(60000);
  TEST_ASSERT_INT_WITHIN(1, 10, hostNetwork().mdnsQueries - before);
}

// Somebody else in the network has Inventatory too, and that PC answers first.
APP_TEST(test_app_goes_on_to_its_own_pc) {
  Bench bench;
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 7), 8787}, {IPAddress(192, 168, 1, 30), 8787}};
  hostNetwork().mdnsTakesMs = 3000;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 8000));
  bench.scanAndPress("1234", "A");
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());

  // It stays with that one, also after a standby.
  const int searches = hostNetwork().mdnsQueries;
  bench.hold("D", 2300);
  bench.run(5000);
  bench.hold("D", 2300);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 3000));
  TEST_ASSERT_EQUAL_INT(searches, hostNetwork().mdnsQueries);
}

// Twelve other PCs announce themselves, and none of them can be reached.
APP_TEST(test_app_goes_through_the_whole_list) {
  Bench bench;
  hostNetwork().mdnsTakesMs = 3000;
  for (uint8_t index = 0; index < 12; ++index) {
    hostNetwork().otherPcs.emplace_back(IPAddress(10, 0, 0, index), 8787);
    hostNetwork().deadAddresses.emplace_back(10, 0, 0, index);
  }
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 40000));
}

// The PC gets a new address while the scanner still tries the old ones.
APP_TEST(test_app_finds_a_pc_that_moved_during_the_first_tries) {
  Bench bench;
  hostNetwork().mdnsTakesMs = 3000;
  hostNetwork().moreAddresses.assign(30, IPAddress(172, 17, 0, 1));
  hostNetwork().deadAddresses = {IPAddress(172, 17, 0, 1)};
  bench.powerOn();
  bench.run(1500);
  hostNetwork().hasMoreAddresses = false;
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 12000));
}

// Quick again after Wi-Fi was gone, even if the PC was off for long before.
APP_TEST(test_app_is_quick_again_once_wifi_is_back) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOn();
  bench.run(60000);
  bench.wifi(false);
  bench.run(5000);
  bench.pcRunning(true);
  hostNetwork().lostConnects = 3;
  bench.wifi(true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return WiFi.isConnected(); }, 20000));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 3500));
}

// Its own PC is off, and somebody else's PC is the last one in the list.
APP_TEST(test_app_finds_its_own_pc_behind_two_others_once_it_is_on) {
  Bench bench;
  hostNetwork().mdnsTakesMs = 3000;
  hostNetwork().otherPcs = {{IPAddress(192, 168, 1, 7), 8787}, {IPAddress(192, 168, 1, 8), 8787}};
  hostNetwork().deadAddresses = {IPAddress(192, 168, 1, 7)};
  hostNetwork().mdnsFindsServer = false;
  bench.powerOn();
  bench.run(30000);
  TEST_ASSERT_TRUE(bench.shows("PC offline"));
  hostNetwork().mdnsFindsServer = true;
  // It asks every 6 s by now, and the old list ends first.
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 40000));
}

// Between two searches it waits for 5 s, and the search itself ends with the first answer.
APP_TEST(test_app_finds_a_pc_that_was_restarted_without_a_long_search) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pcRunning(false);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.shows("PC connected"); }, 60000));
  // While nobody answers, each search takes its 3 s.
  bench.run(20000);
  bench.pcRunning(true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC connected"); }, 7000));
}

// Inventatory waits up to 3 s for its database, for example while it saves a large inventory.
APP_TEST(test_app_a_slow_pc_is_not_offline) {
  Bench bench;
  bench.pc.nameItem("1234", "RES 10K");
  bench.powerOnAndConnect();
  hostNetwork().answerAfterMs = 3500;
  const int before = bench.pc.requests();
  bench.scanAndPress("1234", "7A");
  bench.run(12000);
  TEST_ASSERT_TRUE(bench.everShowedAmount(7, "RES 10K"));
  TEST_ASSERT_FALSE(bench.everShowed("PC offline"));
  EXPECT_TEXT("1234:+7", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
  TEST_ASSERT_LESS_THAN(6, bench.pc.requests() - before);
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
  // It doesn't hurry for the result of a scan that has others behind it.
  bench.run(800);
  TEST_ASSERT_EQUAL_INT(before + 1, bench.pc.requests());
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

// Like the real Inventatory, which books a scan just after it has answered.
APP_TEST(test_app_the_result_comes_soon_after_the_scan) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = true; });
  bench.scanAndPress("1234", "7A");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.queued() == 0; }, 1000));
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = false; });
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.confirmedResults().size() == 1; }, 600));
  EXPECT_TEXT("1234:+7", bench.pc.stock());
}

// An update of Inventatory or a question on its screen can hold the scans back for hours, and every request costs battery.
APP_TEST(test_app_a_pc_that_books_nothing_is_not_asked_all_the_time) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = true; });
  bench.scanAndPress("1234", "A");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.queued() == 0; }, 1000));
  const int before = bench.pc.requests();
  bench.run(20000);
  TEST_ASSERT_LESS_OR_EQUAL_INT(23, bench.pc.requests() - before);
}

// "Not saved" means: scan it again. The result of the scan before must not cover it.
APP_TEST(test_app_a_result_does_not_cover_an_error) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = true; });
  bench.scanAndPress("0001", "A");
  bench.run(3000);
  bench.scan("0002");
  host_nvs::Faults broken;
  broken.failWrites = true;
  host_nvs::inject(broken);
  bench.press('A');
  host_nvs::inject({});
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = false; });
  bench.run(5000);
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  TEST_ASSERT_TRUE(bench.pc.confirmedResults().empty());

  bench.press('C');
  bench.run(5000);
  TEST_ASSERT_EQUAL_UINT32(1, bench.pc.confirmedResults().size());
  EXPECT_TEXT("0001:+1", bench.pc.stock());
}

// Flashed with another device name while two scans wait. The PC knows them, and this scanner, by the old one.
void queueUnderOldName(Bench& bench) {
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "A");
  bench.cutPower();
  const std::string oldName = "Inventatory-SCANNER-OLD";
  auto& stored = host_nvs::storage().at("outbox/inv_outbox").at("device");
  stored.assign(oldName.c_str(), oldName.c_str() + oldName.size() + 1);
  bench.pcRunning(true);
}

bool lastRequestUsedOldName(const Bench& bench) {
  return bench.pc.lastBody().find("\"deviceId\":\"Inventatory-SCANNER-OLD\"") != std::string::npos;
}

APP_TEST(test_app_waiting_scans_go_out_under_the_name_they_were_made_with) {
  Bench bench;
  queueUnderOldName(bench);
  bench.powerOnAndConnect();
  TEST_ASSERT_TRUE(lastRequestUsedOldName(bench));
}

// The queue cannot be read at the start, so the scanner learns the name only from the repair.
APP_TEST(test_app_repaired_scans_go_out_under_the_name_they_were_made_with) {
  Bench bench;
  queueUnderOldName(bench);
  host_nvs::storage()["outbox/inv_outbox"]["e0"].resize(10);
  bench.powerOnAndConnect();
  TEST_ASSERT_FALSE(lastRequestUsedOldName(bench));
  for (const char key : {'C', '3', 'A'}) bench.press(key);
  bench.run(20000);
  TEST_ASSERT_TRUE(lastRequestUsedOldName(bench));
  EXPECT_TEXT("0002:+1", bench.pc.stock());
  for (const auto& booking : bench.pc.bookings()) {
    TEST_ASSERT_EQUAL_UINT32(0, booking.eventId.find("Inventatory-SCANNER-OLD-"));
  }
}

// Successes of scans made without the PC need no screen of their own. Failures do.
APP_TEST(test_app_a_failure_of_an_offline_scan_is_shown_too) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0042", "A");
  bench.scanAndPress("1234", "B");
  bench.run(3000);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.failCode = "1234"; });
  bench.pcRunning(true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.confirmedResults().size() == 2; }));
  TEST_ASSERT_TRUE(bench.everShowed("Scan rejected"));
  TEST_ASSERT_TRUE(bench.everShowed("Not enough stock"));
}

// The PC took the scan, but the scanner cannot write that down. It says so, and the scan still counts once.
APP_TEST(test_app_a_sent_scan_that_cannot_leave_the_queue_is_reported) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 0; });
  bench.scanAndPress("1234", "A");
  host_nvs::Faults broken;
  broken.failWrites = true;
  host_nvs::inject(broken);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.scansPerRequest = 4; });
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kSyncBlockedCode); }));
  EXPECT_TEXT("1234:+1", bench.queue());

  host_nvs::inject({});
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.queue().empty(); }));
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
  TEST_ASSERT_FALSE(bench.shows(kSyncBlockedCode));
}

// A signed answer that this firmware cannot read: the queue stands still, and the owner can see it.
APP_TEST(test_app_answers_that_make_no_sense_are_reported) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.pc.set([](FakePc::Behaviour& pc) { pc.extraJson = ",\"pendingCount\":-5"; });
  bench.scanAndPress("1234", "A");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kSyncBlockedCode); }));
  EXPECT_TEXT("1234:+1", bench.queue());
  bench.pc.set([](FakePc::Behaviour& pc) { pc.extraJson.clear(); });
  bench.run(10000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
  EXPECT_TEXT("", bench.queue());
}

APP_TEST(test_app_without_its_queue_no_scan_is_called_stored) {
  Bench bench;
  hostPartitionTable().hasOutbox = false;
  hostPartitionTable().canClaimOutbox = false;
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "A");
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  TEST_ASSERT_FALSE(bench.everShowedAmount(1, "Code 1234"));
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

static std::string digiKeyBag(int amount) {
  return "[)>\x1e" "06\x1d" "P311-10.0KHRCT-ND\x1d" "1PRC0603FR-0710KL\x1d" "Q" + std::to_string(amount) + "\x1e\x04";
}

APP_TEST(test_app_a_digikey_bag_brings_its_part_number_and_its_amount) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanBag(digiKeyBag(50));
  TEST_ASSERT_TRUE(bench.shows("Part RC0603FR-0710..."));
  bench.press('B');
  bench.run(3000);
  EXPECT_TEXT("", bench.pc.stock());
  bench.press('A');
  bench.run(3000);
  TEST_ASSERT_EQUAL_INT(1, bench.pc.bookings().size());
  const auto booked = bench.pc.bookings().front();
  EXPECT_TEXT("inventory.receive", booked.type);
  TEST_ASSERT_EQUAL_INT(50, booked.value);
  TEST_ASSERT_TRUE(booked.code.find("311-10.0KHRCT-ND") != std::string::npos);
}

APP_TEST(test_app_the_name_of_a_digikey_part_comes_from_its_digikey_number) {
  Bench bench;
  bench.pc.nameItem("311-10.0KHRCT-ND", "Resistor 10k");
  bench.powerOnAndConnect();
  bench.scanBag(digiKeyBag(50));
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Resistor 10k"));
}

// A Mouser bag has no Mouser number on it, only the number of the manufacturer.
APP_TEST(test_app_a_mouser_bag_is_booked_with_its_line_and_invoice) {
  Bench bench;
  bench.pc.nameItem("74279226101", "Ferrite bead");
  bench.powerOnAndConnect();
  bench.scanBag("[)>\x1e" "06\x1d" "K35194\x1d" "14K003\x1d" "P74279226101\x1d" "Q3\x1d" "11K088863023\x1d" "4LTW\x1d"
                "1VWurth\x1e\x04");
  TEST_ASSERT_TRUE(bench.everShowed("Part 74279226101"));
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Ferrite bead"));
  bench.press('A');
  bench.run(3000);
  TEST_ASSERT_EQUAL_INT(1, bench.pc.bookings().size());
  const auto booked = bench.pc.bookings().front();
  EXPECT_TEXT("inventory.receive", booked.type);
  TEST_ASSERT_EQUAL_INT(3, booked.value);
  for (const char* field : {"14K003", "11K088863023", "P74279226101", "1VWurth"}) {
    TEST_ASSERT_TRUE_MESSAGE(booked.code.find(field) != std::string::npos, field);
  }
}

// Inventatory finds a TME part by its TME number. The number of the manufacturer finds nothing.
APP_TEST(test_app_the_name_of_a_tme_part_comes_from_its_tme_number) {
  Bench bench;
  bench.pc.nameItem("ZL262-40SG", "Socket 40 pin");
  bench.powerOnAndConnect();
  bench.scan("QTY:5 PN:ZL262-40SG MPN:DS1023-1*40S21");
  TEST_ASSERT_TRUE(bench.everShowed("Part DS1023-1*40S21"));
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Socket 40 pin"));
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("PN:ZL262-40SG MPN:DS1023-1*40S21:+5", bench.pc.stock());
}

APP_TEST(test_app_a_bag_without_a_manufacturer_number_shows_the_name_on_it) {
  Bench bench;
  bench.wifi(false);
  bench.powerOn();
  bench.run(2000);
  bench.scanBag("[)>\x1e" "06\x1d" "P311-10.0KHRCT-ND\x1d" "20PRES 10K 1%\x1d" "Q7\x1e\x04");
  TEST_ASSERT_TRUE(bench.everShowed("Part RES 10K 1%"));
  bench.press('A');
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.everShowedAmount(7, "RES 10K 1%"));
}

APP_TEST(test_app_a_stored_scan_keeps_the_name_from_the_pc) {
  Bench bench;
  bench.pc.nameItem("1234", "RES 10K");
  bench.powerOnAndConnect();
  bench.scan("1234");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("RES 10K"); }));
  bench.pcRunning(false);
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("PC offline"); }, 20000));
  TEST_ASSERT_TRUE(bench.shows("RES 10K"));
  TEST_ASSERT_FALSE(bench.shows("Code 1234"));

  // The next one has no name, so it can't show the last one's.
  bench.scanAndPress("0042", "A");
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Code 0042"));
}

APP_TEST(test_app_a_bag_stored_without_the_pc_shows_the_name_on_it) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOn();
  bench.run(10000);
  bench.scanBag("[)>\x1e" "06\x1d" "P311-10.0KHRCT-ND\x1d" "1PRC0603FR-0710KL\x1d" "20PRES 10K 1%\x1d" "Q7\x1e\x04");
  bench.run(1000);
  bench.press('A');
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.everShowedAmount(7, "RES 10K 1%"));
}

// The maker's number has a character that Inventatory does not take, and there is no name.
APP_TEST(test_app_a_bag_with_only_its_digikey_number_can_be_added) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanBag("[)>\x1e" "06\x1d" "PLM317-ND\x1d" "1PLM*317\x1d" "Q3\x1e\x04");
  TEST_ASSERT_TRUE(bench.shows("Part LM317-ND"));
  bench.press('A');
  bench.run(3000);
  TEST_ASSERT_EQUAL_INT(1, bench.pc.bookings().size());
  TEST_ASSERT_EQUAL_INT(3, bench.pc.bookings().front().value);
}

// A bag can carry your own label and the code of another shop, and the module reads both.
APP_TEST(test_app_a_label_that_cannot_be_used_leaves_the_open_amount_alone) {
  const std::string tooLong = "PN:0123456789012345678901234567890 MPN:0123456789012345678901234567890";
  const std::string otherShop = "[)>\x1e" "06\x1d" "1PRC0603FR-0710KL\x1d" "Q5\x1e\x04";
  for (const bool bag : {false, true}) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.scan("1234");
    bench.press('5');
    bench.keepInView(bag ? otherShop : tooLong, bag ? HostScannerModule::Label::DataMatrix : HostScannerModule::Label::Qr, 0);
    bench.scan("1234");
    TEST_ASSERT_TRUE(bench.shows("Code 1234"));
    bench.press('A');
    bench.run(3000);
    EXPECT_TEXT("1234:+5", bench.pc.stock());
  }
}

// Behind the message no menu is open any more, so its keys do nothing.
APP_TEST(test_app_a_label_that_cannot_be_used_closes_the_menu) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.press('C');
  bench.scan("PN:0123456789012345678901234567890 MPN:0123456789012345678901234567890");
  TEST_ASSERT_TRUE(bench.shows("Label too long"));
  bench.press('1');
  TEST_ASSERT_TRUE(bench.shows("Label too long"));
  bench.press('C');
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
}

APP_TEST(test_app_labels_that_cannot_be_used_say_why) {
  const struct {
    const char* label;
    HostScannerModule::Label kind;
    const char* reason;
  } cases[] = {
      {"[)>\x1e" "06\x1d" "1PRC0603FR-0710KL\x1d" "Q5\x1e\x04", HostScannerModule::Label::DataMatrix, "Not a supported vendor"},
      {"PN:0123456789012345678901234567890 MPN:0123456789012345678901234567890", HostScannerModule::Label::Qr,
       "Label too long"},
      {"]d2 something else", HostScannerModule::Label::DataMatrix, "Scan not recognised"},
      {"]Q3shelf 7", HostScannerModule::Label::Qr, "Scan not recognised"},
      {"shelf 7", HostScannerModule::Label::Qr, "Scan not recognised"},
  };
  for (const auto& bad : cases) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.keepInView(bad.label, bad.kind, 0);
    bench.run(500);
    TEST_ASSERT_TRUE_MESSAGE(bench.shows(kScanRejectedCode), bad.label);
    TEST_ASSERT_TRUE_MESSAGE(bench.shows(bad.reason), bad.label);
    bench.press('A');
    bench.run(3000);
    EXPECT_TEXT("", bench.pc.stock());
    EXPECT_TEXT("", bench.queue());
  }
}

APP_TEST(test_app_a_bag_that_cannot_be_saved_is_refused) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanBag(digiKeyBag(50));
  host_nvs::faults().failWrites = true;
  bench.press('A');
  TEST_ASSERT_TRUE(bench.shows(kScanNotSavedCode));
  TEST_ASSERT_FALSE(bench.everShowed("Stored"));
}

// Somebody took parts out on the PC in the meantime, so fewer were left than asked for.
APP_TEST(test_app_shows_the_amount_the_pc_booked) {
  Bench bench;
  bench.pc.nameItem("1234", "Resistor");
  bench.pc.set([](FakePc::Behaviour& pc) { pc.shortBy = 2; });
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "5B");
  bench.run(5000);
  EXPECT_TEXT("1234:-3", bench.pc.stock());
  TEST_ASSERT_TRUE(bench.everShowedAmount(3, "Resistor"));
  TEST_ASSERT_FALSE(bench.everShowedAmount(5, "Resistor"));
}

// The module reads a label again as long as it stays in view.
APP_TEST(test_app_a_label_left_in_view_does_not_change_the_typed_amount) {
  for (const bool bag : {false, true}) {
    Bench bench;
    bench.powerOnAndConnect();
    const auto kind = bag ? HostScannerModule::Label::DataMatrix : HostScannerModule::Label::Qr;
    const auto label = bag ? digiKeyBag(50) : std::string("1234");
    bench.keepInView(label, kind, 0);
    bench.press('2');
    bench.press('5');
    bench.keepInView(label, kind, 6000);
    bench.press('A');
    bench.run(3000);
    TEST_ASSERT_EQUAL_INT(1, bench.pc.bookings().size());
    TEST_ASSERT_EQUAL_INT(25, bench.pc.bookings().front().value);
  }
}

APP_TEST(test_app_another_label_or_a_second_scan_starts_a_new_amount) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scan("1234");
  bench.press('7');
  bench.scanAndPress("0042", "A");
  bench.run(3000);
  // Typed wrong, so the label is scanned once more.
  bench.scan("1234");
  bench.press('2');
  bench.press('5');
  bench.run(4000);
  bench.scanAndPress("1234", "3A");
  bench.run(3000);
  EXPECT_TEXT("0042:+1 1234:+3", bench.pc.stock());
}

APP_TEST(test_app_a_reel_of_ten_thousand_is_booked) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanBag(digiKeyBag(10000));
  TEST_ASSERT_TRUE(bench.shows("10000"));
  bench.press('A');
  bench.run(3000);
  TEST_ASSERT_EQUAL_INT(1, bench.pc.bookings().size());
  TEST_ASSERT_EQUAL_INT(10000, bench.pc.bookings().front().value);
}

// Five digits fit on the screen, so a larger amount is refused, and the owner has to know that.
APP_TEST(test_app_a_bag_of_a_hundred_thousand_is_refused_on_the_screen) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanBag(digiKeyBag(100000));
  bench.run(500);
  TEST_ASSERT_TRUE(bench.shows(kScanRejectedCode));
  bench.press('C');

  // An amount that is open stays open.
  bench.scan("1234");
  bench.scanBag(digiKeyBag(100000));
  bench.run(500);
  TEST_ASSERT_TRUE(bench.shows("Code 1234"));
}

// A contact that closes for less than one scan of the keypad is noise.
APP_TEST(test_app_a_bouncing_key_is_no_key) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scan("1234");
  bench.press('2');
  bench.hold("5", 15);
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("1234:+2", bench.pc.stock());
}

// The PC books a scan late, and its result is on the way when Wi-Fi goes. Nobody waits for it any more, so it counts
// like one of a scan made without the PC: no screen of its own.
APP_TEST(test_app_a_result_that_wifi_held_up_gets_no_screen) {
  const auto scanThatWaits = [](Bench& bench) {
    bench.pc.nameItem("1234", "Resistor");
    bench.powerOnAndConnect();
    bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = true; });
    bench.scanAndPress("1234", "A");
  };
  const auto bookNow = [](FakePc::Behaviour& pc) { pc.delayBooking = false; };

  // A power off that was held for too long and taken back.
  for (unsigned long wait = 0; wait < 1200; wait += 50) {
    Bench bench;
    scanThatWaits(bench);
    hostNetwork().answerAfterMs = 400;
    bench.run(wait);
    bench.later(3850, [&bench, bookNow] { bench.pc.set(bookNow); });
    bench.forgetScreens();
    bench.hold("*", 20000);
    bench.run(12000);
    TEST_ASSERT_TRUE(bench.isOn());
    EXPECT_TEXT("1234:+1", bench.pc.stock());
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowedAmount(1, "Resistor"), std::to_string(wait).c_str());
  }
  // An update that was asked for and then declined. It starts after 1.8 s of holding, and Wi-Fi goes in that moment.
  for (unsigned long drop = 1780; drop < 1880; drop += 4) {
    Bench bench;
    bench.offerUpdate();
    scanThatWaits(bench);
    bench.run(3000);
    hostNetwork().answerAfterMs = 100;
    bench.later(drop, [&bench] { bench.wifi(false); });
    bench.later(drop + 1500, [&bench] { bench.wifi(true); });
    bench.hold("*D", 2000);
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Install update?"); }, 20000));
    bench.pc.set(bookNow);
    bench.press('C');
    bench.forgetScreens();
    bench.run(30000);
    EXPECT_TEXT("1234:+1", bench.pc.stock());
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowedAmount(1, "Resistor"), std::to_string(drop).c_str());
  }
}

APP_TEST(test_app_stops_asking_a_pc_that_does_not_name_parts) {
  Bench bench;
  bench.pc.set([](FakePc::Behaviour& pc) { pc.knowsLookups = false; });
  bench.powerOnAndConnect();
  bench.scan("1234");
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Checking inventory"));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Lookup unavailable"); }, 20000));
  bench.run(10000);
  TEST_ASSERT_TRUE(bench.pc.lastBody().find("lookup") == std::string::npos);
  bench.press('A');
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_a_label_read_in_standby_does_not_wait_for_the_wake) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.hold("D", 2500);
  bench.run(1000);
  bench.scan("1234");
  bench.run(1000);
  bench.hold("D", 2500);
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
}

// The PC knows a scan by its id. A second scan under a known id would count as a repeat.
APP_TEST(test_app_an_id_never_repeats_after_the_flash_was_erased) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.run(5000);
  bench.cutPower();
  host_nvs::storage()["outbox/inv_outbox"].clear();
  host_nvs::reboot();
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.run(5000);
  EXPECT_TEXT("0001:+1 0001:+1", bench.pc.stock());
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

APP_TEST(test_app_a_cut_label_does_not_block_the_next_one) {
  Bench bench;
  bench.powerOnAndConnect();
  // The rest of this label never comes.
  bench.sendFromModule("12");
  bench.run(1500);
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

APP_TEST(test_app_a_discard_that_cannot_be_written_is_reported) {
  Bench bench;
  openDiscardQuestion(bench);
  host_nvs::faults().failWrites = true;
  bench.press('A');
  host_nvs::faults() = {};
  TEST_ASSERT_TRUE(bench.shows(kDiscardFailedCode));
  EXPECT_TEXT("0001:+1 0002:+1", bench.queue());
}

APP_TEST(test_app_a_label_does_not_answer_the_discard_question) {
  Bench bench;
  openDiscardQuestion(bench);
  bench.scan("0042");
  bench.run(500);
  TEST_ASSERT_TRUE(bench.shows("Skip stuck scan?"));
}

// Nobody would notice that scans no longer arrive, so each of these ends on the screen.
APP_TEST(test_app_a_pc_that_never_takes_a_scan_is_reported) {
  const std::function<void(FakePc::Behaviour&)> reasons[] = {
      [](auto& pc) { pc.refuseWith = 400; },
      [](auto& pc) { pc.refuseWith = 503; },
      [](auto& pc) { pc.scansPerRequest = 0; },
  };
  for (const auto& reason : reasons) {
    Bench bench;
    bench.powerOnAndConnect();
    bench.pc.set(reason);
    bench.scanAndPress("0001", "A");
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kSyncBlockedCode); }));
    EXPECT_TEXT("0001:+1", bench.queue());
  }
}

// "No scans" tells the PC that everything from before a restored backup has arrived, and it stops asking about them.
APP_TEST(test_app_a_queue_that_cannot_be_read_is_not_reported_as_empty) {
  const std::function<void()> reasons[] = {
      [] { host_nvs::storage()["outbox/inv_outbox"]["e0"].resize(10); },
      [] { host_nvs::faults().failNamedPartitions = true; },
  };
  for (const auto& breakQueue : reasons) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.scanAndPress("0001", "A");
    bench.scanAndPress("0002", "A");
    bench.cutPower();
    breakQueue();
    bench.pcRunning(true);
    bench.powerOnAndConnect();
    TEST_ASSERT_TRUE(bench.pc.lastBody().find("\"queueDepth\":1,") != std::string::npos);
  }
}

APP_TEST(test_app_a_repair_that_cannot_be_written_is_reported) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "A");
  bench.cutPower();
  host_nvs::storage()["outbox/inv_outbox"]["e0"].resize(10);
  bench.powerOnAndConnect();
  bench.press('C');
  bench.press('3');
  host_nvs::faults().failWrites = true;
  bench.press('A');
  TEST_ASSERT_TRUE(bench.shows(kRepairFailedCode));
}

// An older Inventatory does not say how many results are left, so the scanner counts them itself. One too many, and it
// would ask every second for ever.
APP_TEST(test_app_comes_to_rest_with_an_older_pc) {
  Bench bench;
  bench.pc.set([](FakePc::Behaviour& pc) { pc.countsResults = false; });
  bench.powerOnAndConnect();
  bench.scanAndPress("0001", "A");
  bench.scanAndPress("0002", "A");
  bench.run(20000);
  EXPECT_TEXT("0001:+1 0002:+1", bench.pc.stock());
  TEST_ASSERT_EQUAL(2, bench.pc.confirmedResults().size());
  const int before = bench.pc.requests();
  bench.run(20000);
  TEST_ASSERT_INT_WITHIN(1, 4, bench.pc.requests() - before);
}

// Switched on with a label in view, the module can send the end of it before it answers.
APP_TEST(test_app_the_end_of_a_label_after_power_on_opens_nothing) {
  NEEDS_THE_LOG();
  for (unsigned long ms = 0; ms < 1000; ms += 25) {
    Bench bench;
    bench.later(ms, [] {
      if (hostBoard().logText().find("GM65 ready") == std::string::npos) hostBoard().scanner.send("0234\r\n");
    });
    bench.powerOn();
    bench.run(2000);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("0234"), std::to_string(ms).c_str());
    bench.scan("1234");
    bench.run(1000);
    TEST_ASSERT_TRUE(bench.shows("1234"));
  }
}

APP_TEST(test_app_the_end_of_a_label_after_a_wake_opens_nothing) {
  Bench bench;
  bench.powerOnAndConnect();
  bench.hold("D", 2500);
  bench.run(2000);
  // The scanner wakes after 1.8 s of holding.
  bench.later(1850, [] { hostBoard().scanner.send("0234\r\n"); });
  bench.hold("D", 2000);
  bench.run(1000);
  TEST_ASSERT_FALSE(bench.everShowed("0234"));
  bench.scan("1234");
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("1234"));
}

// millis() has 32 bits on the chip: past half of them a moment looks as if it were still to come, and after all of
// them it starts again. Only a 32-bit build shows it (README, "As long as on the chip").
APP_TEST(test_app_scans_after_weeks_without_a_restart) {
  constexpr unsigned long kDayMs = 24UL * 60UL * 60UL * 1000UL;
  Bench bench;
  bench.powerOnAndConnect();
  std::string stock;
  for (const unsigned long days : {20UL, 10UL, 25UL}) {
    host_tasks::skip(days * kDayMs);
    bench.run(10000);
    bench.scanAndPress("1234", "A");
    bench.run(3000);
    stock += stock.empty() ? "1234:+1" : " 1234:+1";
    EXPECT_TEXT(stock, bench.pc.stock());
  }
}
