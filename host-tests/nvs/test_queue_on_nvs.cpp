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
    if (queue_->begin(kNamespace, device_, freshSequence_ += 1000000U) && !queue_->load()) queue_->reload();
  }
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
    device_ = kDevice;
  }

  // The first scan waiting is damaged, so nobody can keep it.
  void damageOldestScan() {
    queue_.reset();
    Preferences prefs;
    prefs.begin(kNamespace, false, kOutboxPartition);
    prefs.putBytes(("e" + std::to_string(kOldScans)).c_str(), "x", 1);
    prefs.end();
    stored_.erase(stored_.begin() + kOldScans);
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
  std::set<std::string> seenByPc_;
  std::map<std::string, int> booked_;
};

using Job = std::function<void(Scanner&)>;

void failEveryAccess(const Job& prepare, const Job& job, int queuePages = flash_chip::kQueuePages,
                     bool repairMayGiveUpOne = false) {
  const auto broken = flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) {
    flash_chip::replace(queuePages);
    Scanner scanner;
    prepare(scanner);
    failure.during([&] {
      job(scanner);
      if (!failure.isOver()) return;
      // The owner goes on, and the scanner is switched off much later.
      scanner.scan(2);
      scanner.sync();
      scanner.scan(9);
    });
    scanner.restart();
    scanner.repairIfAsked();
    scanner.syncAll();
    // When flash dies for good right after the scan was written, nobody can know that it was.
    return scanner.brokenPromise(failure.isForGood(), repairMayGiveUpOne);
  });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// One flash page takes about six scans, so these jobs begin new pages.
void test_queue_keeps_its_promise_while_scanning_offline() {
  failEveryAccess([](Scanner& scanner) { scanner.scan(4); }, [](Scanner& scanner) { scanner.scan(8); });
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

void test_queue_keeps_its_promise_during_a_repair() {
  failEveryAccess(
      [](Scanner& scanner) {
        scanner.haveWaitingScansUnderAnOldName();
        scanner.damageOldestScan();
      },
      [](Scanner& scanner) { scanner.repairIfAsked(); });
}

// Every page was used, so NVS moves old values and erases a page whenever it needs a new one.
void test_queue_keeps_its_promise_on_used_flash() {
  failEveryAccess(
      [](Scanner& scanner) {
        for (int round = 0; round < 12; ++round) {
          scanner.scan(5);
          scanner.sync();
          scanner.sync();
        }
        scanner.scan(5);
      },
      [](Scanner& scanner) {
        scanner.scan(6);
        scanner.sync();
      },
      8);
}

}  // namespace

void runQueueOnNvsTests() {
  RUN_TEST(test_queue_keeps_its_promise_while_scanning_offline);
  RUN_TEST(test_queue_keeps_its_promise_while_scans_are_made_and_sent);
  RUN_TEST(test_queue_keeps_its_promise_at_the_first_start);
  RUN_TEST(test_queue_keeps_its_promise_at_a_start_with_waiting_scans);
  RUN_TEST(test_queue_keeps_its_promise_during_a_repair);
  RUN_TEST(test_queue_keeps_its_promise_on_used_flash);
}
