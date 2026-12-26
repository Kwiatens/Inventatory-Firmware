// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The queue on the real NVS library, on a chip whose flash fails. Every test repeats one job and moves the failure
// one access further each time, until a whole job needs no more. Then the scanner starts again with good flash, and
// what it told the owner must be true.
//
// The stand-in of the other tests (shim/Preferences.h) is simpler: it forgets old values at once. NVS keeps the old
// one until the new one is written, and after a failure it can find the old one again.
#include "Preferences.h"
#include "flash_chip.h"
#include "storage/outbox_store.h"

#include <unity.h>

#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <vector>

using namespace inventatory_scan;
using flash_chip::Fault;

void runQueueOnNvsTests();

namespace {

constexpr char kNamespace[] = "inv_outbox";
constexpr char kDevice[] = "R1-TEST";
constexpr char kOldDevice[] = "R1-OLD";
constexpr int kOldScans = 12;

// The queue as InventatoryScanApp uses it, the owner in front of it, and a PC that books every scan id once.
class Scanner {
 public:
  Scanner() { start(); }

  void start() {
    queue_ = std::make_unique<OutboxStore>();
    if (queue_->begin(kNamespace, device_, freshSequence_ += 1000000U)) queue_->load();
  }
  void loseHeader() {
    queue_.reset();
    Preferences prefs;
    prefs.begin(kNamespace, false, kOutboxPartition);
    prefs.remove("hdr");
    prefs.end();
  }
  bool knowsItsQueue() const { return queue_->loaded(); }
  std::size_t waiting() const { return queue_->size(); }
  // Flash works again after it.
  void restart() {
    queue_.reset();
    flash_chip::workAgain();
    flash_chip::restart();
    start();
  }

  void scan() {
    const auto code = std::to_string(++lastCode_);
    const auto result = queue_->enqueue(DeviceEventKind::InventoryAdjust, String(code.c_str()), 1);
    (result == OutboxStore::EnqueueResult::Queued ? stored_ : refused_).push_back(code);
  }
  void scan(int times) {
    while (times-- > 0) scan();
  }

  // Days of scans that are all sent.
  void useFlash(int rounds) {
    while (rounds-- > 0) {
      scan(5);
      sync();
      sync();
    }
  }

  // InventatoryScanApp::maybeSync() and handleSyncResponse().
  void sync() {
    constexpr std::size_t kScansPerRequest = 4;
    DeviceEventRecord scans[kScansPerRequest];
    std::size_t count = 0;
    const auto readOldest = [&] {
      while (count < kScansPerRequest && queue_->peek(count, scans[count])) ++count;
    };
    readOldest();
    const bool scansMayWait = !queue_->loaded() || !queue_->empty();
    if (count == 0 && scansMayWait && !queue_->unreadable() && queue_->reload()) readOldest();
    for (std::size_t index = 0; index < count; ++index) {
      if (seenByPc_.insert(scans[index].eventId.c_str()).second) ++booked_[scans[index].code.c_str()];
    }
    queue_->acceptPrefix(count, 0);
  }
  void syncAll() {
    for (std::size_t request = 0; request <= OutboxStore::kCapacity; ++request) sync();
  }

  // The PC hears nothing of this. It has booked the scans, and will see them again.
  void syncWithLostAnswer() {
    DeviceEventRecord scan;
    for (std::size_t index = 0; index < 4 && queue_->peek(index, scan); ++index) {
      if (seenByPc_.insert(scan.eventId.c_str()).second) ++booked_[scan.code.c_str()];
    }
  }

  void repairIfAsked() {
    std::size_t kept = 0;
    std::size_t dropped = 0;
    if (queue_->unreadable()) queue_->repair(kept, dropped);
    givenUp_ += dropped;
  }

  // Many scans are gone already, so the name lies on a flash page that holds none of the waiting ones. The PC has
  // booked the oldest, but its answer got lost.
  void haveWaitingScansUnderAnOldName() {
    scan(kOldScans);
    syncAll();
    scan(8);
    syncWithLostAnswer();
    getAnotherName();
  }
  // From the next start on.
  void getAnotherName() { device_ = kDevice; }

  // The queue is where firmware before 0.2.5 kept it, and this version starts for the first time.
  void moveToTheOldPlace() {
    queue_.reset();
    std::map<std::string, std::vector<uint8_t>> values;
    Preferences prefs;
    prefs.begin(kNamespace, true, kOutboxPartition);
    for (const std::string key : {"hdr", "e0", "e1", "e2", "e3", "e4", "e5", "e6", "e7"}) {
      values[key].resize(prefs.getBytesLength(key.c_str()));
      prefs.getBytes(key.c_str(), values[key].data(), values[key].size());
    }
    prefs.end();
    // Everything after these fields is new.
    values["hdr"].resize(16);
    flash_chip::replace();
    prefs.begin(kNamespace, false);
    for (const auto& [key, value] : values) {
      if (!value.empty()) prefs.putBytes(key.c_str(), value.data(), value.size());
    }
    prefs.putString("device", device_);
    prefs.end();
    start();
  }
  // Every answer of the PC with another number of waiting scans writes the header again.
  void writeHeader(int times) {
    while (times-- > 0) queue_->acceptPrefix(0, ++waitingOnThePc_);
  }

  // An update was undone for a while, and firmware before 0.2.5 stored a scan in the place that it knows. The scanner is
  // off after it.
  void olderFirmwareStoresAScan() {
    queue_.reset();
    Preferences prefs;
    prefs.begin(kNamespace, true, kOutboxPartition);
    std::vector<uint8_t> record(prefs.getBytesLength("e0"));
    prefs.getBytes("e0", record.data(), record.size());
    prefs.end();
    const auto code = std::to_string(++lastCode_);
    const uint32_t sequence = 900001U;
    std::memcpy(record.data(), &sequence, sizeof(sequence));
    std::memcpy(record.data() + 12, code.c_str(), code.size() + 1);
    const struct {
      uint32_t magic = 0x48534f51U;
      uint16_t version = 5, count = 1, head = 0, reserved = 0;
      uint32_t nextSequence = 900002U;
    } header;
    prefs.begin(kNamespace, false);
    prefs.putBytes("e0", record.data(), record.size());
    prefs.putBytes("hdr", &header, sizeof(header));
    prefs.putString("device", device_);
    prefs.end();
    stored_.push_back(code);
  }
  bool asksForRepair() const { return queue_->unreadable(); }

  // The first scan waiting is damaged, so nobody can keep it.
  void damageOldestScan(int slot = kOldScans) {
    queue_.reset();
    Preferences prefs;
    prefs.begin(kNamespace, false, kOutboxPartition);
    prefs.putBytes(("e" + std::to_string(slot)).c_str(), "x", 1);
    prefs.end();
    stored_.erase(stored_.begin() + slot);
    restart();
  }

  // Empty when every scan called stored was booked once and no refused one was booked. A scan that a repair gave up
  // is not lost silently: the scanner asked before it did.
  std::string brokenPromise(bool refusedMayBeThere, bool repairMayGiveUpOne) const {
    std::size_t missing = 0;
    for (const auto& code : stored_) {
      const auto found = booked_.find(code);
      if (found != booked_.end() && found->second > 1) return "scan " + code + " is booked twice";
      if (found == booked_.end() && ++missing > (repairMayGiveUpOne && givenUp_ == 1 ? 1U : 0U)) {
        return "scan " + code + " is lost";
      }
    }
    for (const auto& code : refused_) {
      if (!refusedMayBeThere && booked_.count(code) > 0) return "scan " + code + " was refused, and booked";
    }
    return queue_->loaded() ? "" : "the queue is not there";
  }

 private:
  std::unique_ptr<OutboxStore> queue_;
  const char* device_ = kOldDevice;
  uint32_t freshSequence_ = 1U;
  int lastCode_ = 1000;
  std::vector<std::string> stored_;
  std::vector<std::string> refused_;
  std::size_t givenUp_ = 0;
  uint16_t waitingOnThePc_ = 0;
  std::set<std::string> seenByPc_;
  std::map<std::string, int> booked_;
};

using Job = std::function<void(Scanner&)>;

// So few that they are all used after some scans.
constexpr int kFewPages = 5;

void failEveryAccess(const Job& prepare, const Job& job, int queuePages = flash_chip::kQueuePages,
                     bool repairMayGiveUpOne = false) {
  const auto broken = flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
    flash_chip::replace(queuePages);
    Scanner scanner;
    prepare(scanner);
    bool asks = false;
    failure.during([&] {
      job(scanner);
      if (!failure.isOver()) return;
      asks = scanner.asksForRepair();
      // The owner goes on, and the scanner is switched off much later.
      scanner.scan(2);
      scanner.sync();
      scanner.scan(9);
    });
    if (asks && !repairMayGiveUpOne) return std::string("the scanner asks for a repair");
    scanner.restart();
    scanner.repairIfAsked();
    scanner.syncAll();
    // When flash dies for good right after the scan was written, nobody can know that it was.
    return scanner.brokenPromise(failure.isForGood(), repairMayGiveUpOne);
  });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// One flash page takes nine scans: 10 of its 126 entries for a scan, and 3 for the header after it. Where the header and the scan lie on it decides what a failure takes away.
void test_queue_keeps_its_promise_while_scanning_offline() {
  for (int waiting = 0; waiting < 16; ++waiting) {
    failEveryAccess([waiting](Scanner& scanner) { scanner.scan(waiting); },
                    [](Scanner& scanner) { scanner.scan(2); });
  }
}

// After one failed read NVS can keep two headers. Which one a start finds depends on where they lie by then.
void test_queue_keeps_its_promise_when_switched_off_soon_after_a_failure() {
  for (int scansAfter = 0; scansAfter < 16; ++scansAfter) {
    const auto broken = flash_chip::firstBrokenPromise(
        {Fault::OneRead, Fault::OneWrite}, [scansAfter](const flash_chip::Failure& failure) -> std::string {
          flash_chip::replace();
          Scanner scanner;
          scanner.scan(14);
          failure.during([&] { scanner.scan(1 + scansAfter); });
          if (scanner.asksForRepair()) return std::string("the scanner asks for a repair");
          scanner.restart();
          scanner.repairIfAsked();
          scanner.syncAll();
          return scanner.brokenPromise(false, false);
        });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

void test_queue_keeps_its_promise_while_scans_are_made_and_sent() {
  failEveryAccess([](Scanner& scanner) { scanner.scan(5); },
                  [](Scanner& scanner) {
                    for (int round = 0; round < 4; ++round) {
                      scanner.scan(3);
                      scanner.sync();
                    }
                  });
}

// Nothing but answers of the PC after the failure, so no new scan makes the queue open its partition again.
void test_queue_keeps_its_promise_while_scans_are_only_sent() {
  failEveryAccess([](Scanner& scanner) { scanner.scan(9); },
                  [](Scanner& scanner) {
                    for (int request = 0; request < 4; ++request) scanner.sync();
                  });
}

void test_queue_keeps_its_promise_at_the_first_start() {
  failEveryAccess([](Scanner&) { flash_chip::replace(); },
                  [](Scanner& scanner) {
                    scanner.start();
                    scanner.scan(3);
                  });
}

// NVS erases a value whose first entry it cannot read while it opens a partition. Nothing above it can help: the
// scanner asks for a repair, and that gives up the one scan.
void test_queue_keeps_its_promise_at_a_start_with_waiting_scans() {
  failEveryAccess(
      [](Scanner& scanner) { scanner.haveWaitingScansUnderAnOldName(); },
      [](Scanner& scanner) {
        flash_chip::restart();
        scanner.start();
        scanner.repairIfAsked();
        scanner.scan();
      },
      flash_chip::kQueuePages, true);
}

// The PC knows a scan by its id, and the name is a part of it. A name that is not in flash for sure would be another one at
// the next start, and a scan with a lost answer would count twice.
void test_queue_keeps_its_promise_when_the_scanner_gets_another_name() {
  const auto broken = flash_chip::firstBrokenPromise(
      {Fault::OneRead, Fault::OneWrite}, [](const flash_chip::Failure& failure) {
        flash_chip::replace();
        Scanner scanner;
        scanner.scan(3);
        scanner.syncAll();
        scanner.getAnotherName();
        failure.during([&] {
          flash_chip::restart();
          scanner.start();
          scanner.scan(7);
          scanner.syncWithLostAnswer();
        });
        scanner.restart();
        scanner.repairIfAsked();
        scanner.syncAll();
        return scanner.brokenPromise(false, false);
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

void test_queue_keeps_its_promise_during_a_repair() {
  failEveryAccess(
      [](Scanner& scanner) {
        scanner.haveWaitingScansUnderAnOldName();
        scanner.damageOldestScan();
      },
      [](Scanner& scanner) { scanner.repairIfAsked(); });
}

// The PC has booked some of the scans already, so they need the name that they were sent under also in the new place.
void test_queue_keeps_its_promise_during_a_repair_of_the_old_place() {
  const auto broken = flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [](const flash_chip::Failure& failure) {
    flash_chip::replace();
    Scanner scanner;
    scanner.scan(6);
    scanner.syncWithLostAnswer();
    scanner.damageOldestScan(0);
    scanner.moveToTheOldPlace();
    scanner.getAnotherName();
    scanner.restart();
    failure.during([&] { scanner.repairIfAsked(); });
    // Only a start opens the old place again, and then the scanner asks once more.
    scanner.restart();
    scanner.repairIfAsked();
    scanner.syncAll();
    return scanner.brokenPromise(false, false);
  });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// When the bytes of a header end exactly at the end of a page, one failed write takes both away, the old and the new
// one. A header takes 3 of the 126 entries of a page, and one more scan moves it by one entry. So one page and three
// numbers of scans reach every position.
constexpr int kHeadersPerPage = 42;

void test_queue_keeps_its_promise_when_the_header_is_lost() {
  for (const int waiting : {3, 4, 5}) {
    failEveryAccess([waiting](Scanner& scanner) { scanner.scan(waiting); },
                    [](Scanner& scanner) { scanner.writeHeader(kHeadersPerPage); });
  }
}

// Until the new version is confirmed the old queue stays, for a way back. It must not come in a second time.
void test_queue_keeps_its_promise_after_an_old_queue_moved_in() {
  for (const int waiting : {5, 6, 7}) {
    failEveryAccess(
        [waiting](Scanner& scanner) {
          scanner.scan(waiting);
          scanner.moveToTheOldPlace();
          scanner.scan(2);
          scanner.syncAll();
        },
        [](Scanner& scanner) { scanner.writeHeader(kHeadersPerPage); });
  }
}

// The start joins two queues, and the scanner is switched off again before it is used. When the header lies across the
// end of a page, one failed read makes NVS erase it.
void test_queue_keeps_its_promise_when_only_started() {
  for (int position = 30; position < 35; ++position) {
    const auto broken = flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) {
      flash_chip::replace();
      Scanner scanner;
      scanner.scan(5 + position % 3);
      scanner.writeHeader(position / 3);
      scanner.olderFirmwareStoresAScan();
      failure.during([&] {
        flash_chip::restart();
        scanner.start();
      });
      scanner.restart();
      scanner.repairIfAsked();
      scanner.syncAll();
      return scanner.brokenPromise(false, true);
    });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

// The scans lie on several pages, and a failed read hides one page. A part of the queue looks like a whole one then.
void test_queue_without_a_header_is_whole_or_not_there() {
  constexpr int kScans = 15;
  const auto broken = flash_chip::firstBrokenPromise(
      {Fault::OneRead}, [](const flash_chip::Failure& failure) -> std::string {
        flash_chip::replace();
        Scanner scanner;
        scanner.scan(kScans);
        scanner.loseHeader();
        failure.during([&] {
          flash_chip::restart();
          scanner.start();
        });
        if (!scanner.knowsItsQueue() || scanner.waiting() == kScans) return "";
        return "found only " + std::to_string(scanner.waiting()) + " scans";
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// Every page was used, so NVS erases one whenever it needs a new one.
void test_queue_keeps_its_promise_on_used_flash() {
  failEveryAccess(
      [](Scanner& scanner) {
        scanner.useFlash(12);
        scanner.scan(5);
      },
      [](Scanner& scanner) {
        scanner.scan(6);
        scanner.sync();
      },
      8);
}

// The scanner opens its partition again after the first failure, and the second one comes while it does.
void test_queue_keeps_its_promise_when_flash_fails_twice() {
  for (const int rounds : {0, 9}) {
    const auto broken = flash_chip::firstBrokenPromiseAfterTwo([rounds](const flash_chip::Failure& failure) {
      flash_chip::replace(kFewPages);
      Scanner scanner;
      scanner.useFlash(rounds);
      scanner.scan(5);
      failure.during([&] {
        scanner.scan(3);
        scanner.sync();
        scanner.scan(2);
        scanner.sync();
      });
      const bool asks = scanner.asksForRepair();
      scanner.restart();
      scanner.repairIfAsked();
      scanner.syncAll();
      return scanner.brokenPromise(true, asks);
    });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

// Free pages lie before the newest one when all of them were used once. A failed read can hide the newest page then,
// and NVS would write the next scan as if that page had never been there.
void test_queue_keeps_its_promise_at_a_start_on_used_flash() {
  for (const int waiting : {5, 6, 7}) {
    const auto broken =
        flash_chip::firstBrokenPromise({Fault::OneRead}, [waiting](const flash_chip::Failure& failure) {
          flash_chip::replace(kFewPages);
          Scanner scanner;
          scanner.useFlash(6);
          scanner.scan(waiting);
          failure.during([&] {
            flash_chip::restart();
            scanner.start();
            scanner.scan(2);
            scanner.sync();
            scanner.scan(9);
          });
          scanner.restart();
          scanner.repairIfAsked();
          scanner.syncAll();
          return scanner.brokenPromise(false, true);
        });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

}  // namespace

void runQueueOnNvsTests() {
  RUN_TEST(test_queue_keeps_its_promise_while_scanning_offline);
  RUN_TEST(test_queue_keeps_its_promise_when_switched_off_soon_after_a_failure);
  RUN_TEST(test_queue_keeps_its_promise_while_scans_are_made_and_sent);
  RUN_TEST(test_queue_keeps_its_promise_while_scans_are_only_sent);
  RUN_TEST(test_queue_keeps_its_promise_at_the_first_start);
  RUN_TEST(test_queue_keeps_its_promise_at_a_start_with_waiting_scans);
  RUN_TEST(test_queue_keeps_its_promise_when_the_scanner_gets_another_name);
  RUN_TEST(test_queue_keeps_its_promise_during_a_repair);
  RUN_TEST(test_queue_keeps_its_promise_during_a_repair_of_the_old_place);
  RUN_TEST(test_queue_keeps_its_promise_when_the_header_is_lost);
  RUN_TEST(test_queue_keeps_its_promise_after_an_old_queue_moved_in);
  RUN_TEST(test_queue_keeps_its_promise_when_only_started);
  RUN_TEST(test_queue_without_a_header_is_whole_or_not_there);
  RUN_TEST(test_queue_keeps_its_promise_on_used_flash);
  RUN_TEST(test_queue_keeps_its_promise_when_flash_fails_twice);
  RUN_TEST(test_queue_keeps_its_promise_at_a_start_on_used_flash);
}
