// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The queue moved from 16 slots in the "nvs" partition to 128 slots in its own one. A scanner that is
// updated with scans still queued must keep each of them exactly once, in order and under the same
// event id, also when power is cut at any write of the move.
#include <unity.h>

#include <cstdint>
#include <cstring>

#include "Preferences.h"
#include "storage/outbox_store.h"

using namespace inventatory_scan;

void runHostOutboxMoveTests();

void test_host_outbox_old_queue_moves_in_order_with_its_ids();
void test_host_outbox_old_queue_that_moves_twice_gets_new_numbers();
void test_host_outbox_repaired_old_queue_moves_too();
void test_host_outbox_empty_old_queue_keeps_its_sequence();
void test_host_outbox_power_cut_at_every_write_of_the_move_keeps_the_queue();
void test_host_outbox_old_queue_with_a_lost_record_waits_for_repair();
void test_host_outbox_power_cut_at_every_write_of_an_old_queue_repair();
void test_host_outbox_old_queue_with_a_damaged_header_waits_for_repair();
void test_host_outbox_leftovers_never_replace_the_new_queue();
void test_host_outbox_scans_made_after_a_rollback_join_the_queue();
void test_host_outbox_scans_made_after_a_rollback_wait_for_room();
void test_host_outbox_rollback_never_reuses_an_id();
void test_host_outbox_repair_here_keeps_scans_of_older_firmware();
void test_host_outbox_full_queue_survives_a_reboot_and_a_repair();
void test_host_outbox_one_failed_write_during_the_move_loses_nothing();
void test_host_outbox_failed_lookups_do_not_hide_a_queue();
void test_host_outbox_old_place_that_cannot_open_refuses_scans();

namespace {

constexpr char kNamespace[] = "inv_outbox";
constexpr char kOldDevice[] = "R1-OLD";
constexpr char kDevice[] = "R1-TEST";
constexpr std::size_t kOldSlots = 16;
constexpr uint32_t kFirstSequence = 5000001;
constexpr uint32_t kFreshStart = 0x3001U;
// How far the numbers jump at a takeover, so that older firmware cannot reach them after a rollback.
constexpr uint32_t kGap = 1000000;

// The stored bytes of the older firmware (header versions 5 and 6), written out here so that a change
// to the store's own structs cannot hide a broken move.
struct OldHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t count;
  uint16_t head;
  uint16_t desktopPending;
  uint32_t nextSequence;
};
static_assert(sizeof(OldHeader) == 16, "the old header is 16 bytes");
struct OldRecord {
  uint32_t sequence;
  int32_t value;
  uint8_t kind;
  uint8_t reserved[3];
  char code[65];
  char manufacturer[48];
  char manufacturerPartNumber[65];
  char encodedPartName[64];
};
static_assert(sizeof(OldRecord) == 256, "the old record is 256 bytes");

String codeOf(std::size_t index) { return String("C") + String(static_cast<unsigned>(index)); }

// `count` scans from slot `head` on, so a head near 15 wraps around the ring.
void storeOldQueue(std::size_t count, std::size_t head, uint16_t version = 5, uint32_t firstSequence = kFirstSequence) {
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false));
  for (std::size_t index = 0; index < count; ++index) {
    OldRecord record{};
    record.sequence = static_cast<uint32_t>(firstSequence + index);
    record.value = index % 2 ? -3 : 7;
    record.kind = 1;
    std::strcpy(record.code, codeOf(index).c_str());
    std::strcpy(record.encodedPartName, "Bracket");
    const auto key = String(version == 5 ? "e" : "f") + String(static_cast<unsigned>((head + index) % kOldSlots));
    TEST_ASSERT_EQUAL_UINT32(sizeof(record), prefs.putBytes(key.c_str(), &record, sizeof(record)));
  }
  const OldHeader header{0x48534f51UL, version, static_cast<uint16_t>(count), static_cast<uint16_t>(head), 2,
                         static_cast<uint32_t>(firstSequence + count)};
  TEST_ASSERT_EQUAL_UINT32(sizeof(header), prefs.putBytes("hdr", &header, sizeof(header)));
  TEST_ASSERT_TRUE(prefs.putString("device", kOldDevice) > 0);
}

bool boot(OutboxStore& outbox) { return outbox.begin(kNamespace, kDevice, kFreshStart) && outbox.load(); }

// Scan `lost` is missing; -1 means none is.
void expectOldScans(const OutboxStore& outbox, std::size_t count, int lost = -1) {
  TEST_ASSERT_EQUAL_UINT32(lost < 0 ? count : count - 1U, outbox.size());
  std::size_t offset = 0;
  for (std::size_t index = 0; index < count; ++index) {
    if (static_cast<int>(index) == lost) continue;
    DeviceEventRecord event;
    TEST_ASSERT_TRUE(outbox.peek(offset++, event));
    TEST_ASSERT_EQUAL_STRING(codeOf(index).c_str(), event.code.c_str());
    TEST_ASSERT_EQUAL_INT(index % 2 ? -3 : 7, event.value);
    TEST_ASSERT_EQUAL_STRING("Bracket", event.encodedPartName.c_str());
    // The desktop knows a repeat by this id, so it must not change on the way.
    const auto id = String(kOldDevice) + "-" + String(static_cast<unsigned long>(kFirstSequence + index));
    TEST_ASSERT_EQUAL_STRING(id.c_str(), event.eventId.c_str());
  }
}

bool oldPlaceHas(const char* key) {
  Preferences prefs;
  return prefs.begin(kNamespace, true) && prefs.isKey(key);
}

void loseOldRecord(const char* key) {
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false));
  TEST_ASSERT_TRUE(prefs.remove(key));
}

}  // namespace

void test_host_outbox_old_queue_moves_in_order_with_its_ids() {
  storeOldQueue(16, 13);
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  expectOldScans(outbox, 16);
  TEST_ASSERT_EQUAL_UINT16(2, outbox.desktopPending());
  // A rollback must still find the queue. Only a confirmed firmware erases it.
  TEST_ASSERT_TRUE(oldPlaceHas("hdr"));
  TEST_ASSERT_TRUE(oldPlaceHas("e0"));
  outbox.eraseOldQueue();
  TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
  TEST_ASSERT_FALSE(oldPlaceHas("e0"));

  // The seventeenth scan, which the old queue had no room for.
  TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("NEW"), 1) ==
                   OutboxStore::EnqueueResult::Queued);
  host_nvs::reboot();
  OutboxStore rebooted;
  TEST_ASSERT_TRUE(boot(rebooted));
  TEST_ASSERT_EQUAL_UINT32(17, rebooted.size());
  DeviceEventRecord added;
  TEST_ASSERT_TRUE(rebooted.peek(16, added));
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kFirstSequence + 16 + kGap, added.sequence);
}

// All was sent, the header is gone, and the old queue is still there because the update was not confirmed yet.
void test_host_outbox_old_queue_that_moves_twice_gets_new_numbers() {
  storeOldQueue(3, 0);
  uint32_t firstEnd = 0;
  {
    OutboxStore outbox;
    TEST_ASSERT_TRUE(boot(outbox));
    TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("NEW"), 1) ==
                     OutboxStore::EnqueueResult::Queued);
    firstEnd = outbox.nextSequence();
    TEST_ASSERT_TRUE(outbox.acceptPrefix(4, 0));
  }
  host_nvs::storage()["outbox/inv_outbox"].erase("hdr");
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, kDevice, kFreshStart + 5000U) && outbox.load());
  expectOldScans(outbox, 3);
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(firstEnd, outbox.nextSequence());
}

void test_host_outbox_repaired_old_queue_moves_too() {
  storeOldQueue(5, 14, 6);
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  expectOldScans(outbox, 5);
}

void test_host_outbox_empty_old_queue_keeps_its_sequence() {
  storeOldQueue(0, 0);
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  TEST_ASSERT_TRUE(outbox.empty());
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kFirstSequence + kGap, outbox.nextSequence());
  // Nothing is queued under the old device id any more, so the new one applies.
  TEST_ASSERT_EQUAL_STRING(kDevice, outbox.deviceId().c_str());
}

void test_host_outbox_power_cut_at_every_write_of_the_move_keeps_the_queue() {
  for (long long cutAfter = 0; cutAfter <= 12; ++cutAfter) {
    host_nvs::reset();
    storeOldQueue(7, 12);
    host_nvs::faults().writesBeforePowerCut = cutAfter;
    OutboxStore interrupted;
    (void)boot(interrupted);

    host_nvs::reboot();
    OutboxStore recovered;
    TEST_ASSERT_TRUE_MESSAGE(boot(recovered), "queue must load after the cut");
    expectOldScans(recovered, 7);
    recovered.eraseOldQueue();
    TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
  }
}

void test_host_outbox_old_queue_with_a_lost_record_waits_for_repair() {
  storeOldQueue(5, 14);
  loseOldRecord("e0");  // the third scan
  OutboxStore outbox;
  TEST_ASSERT_FALSE(boot(outbox));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_FALSE(outbox.incompatible());
  TEST_ASSERT_TRUE(oldPlaceHas("hdr"));

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(4, salvaged);
  TEST_ASSERT_EQUAL_UINT32(1, dropped);
  expectOldScans(outbox, 5, 2);
  // Repaired means taken over: the next start must not add the scans again.
  OutboxStore rebooted;
  TEST_ASSERT_TRUE(boot(rebooted));
  expectOldScans(rebooted, 5, 2);
  rebooted.eraseOldQueue();
  TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
}

void test_host_outbox_power_cut_at_every_write_of_an_old_queue_repair() {
  for (long long cutAfter = 0; cutAfter <= 10; ++cutAfter) {
    host_nvs::reset();
    storeOldQueue(5, 14);
    loseOldRecord("e0");
    OutboxStore damaged;
    TEST_ASSERT_FALSE(boot(damaged));
    host_nvs::faults().writesBeforePowerCut = cutAfter;
    std::size_t salvaged = 0;
    std::size_t dropped = 0;
    damaged.repair(salvaged, dropped);

    host_nvs::reboot();
    OutboxStore rebooted;
    if (!boot(rebooted)) {
      TEST_ASSERT_TRUE(rebooted.unreadable());
      TEST_ASSERT_TRUE(rebooted.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
    }
    expectOldScans(rebooted, 5, 2);
  }
}

void test_host_outbox_old_queue_with_a_damaged_header_waits_for_repair() {
  storeOldQueue(5, 16);  // no such slot in the old ring, though the new one has it
  OutboxStore outbox;
  TEST_ASSERT_FALSE(boot(outbox));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_TRUE(outbox.incompatible());
  TEST_ASSERT_TRUE(oldPlaceHas("hdr"));

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(5, dropped);
  TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
  TEST_ASSERT_TRUE(outbox.empty());
  TEST_ASSERT_EQUAL_UINT32(kFreshStart, outbox.nextSequence());
}

void test_host_outbox_leftovers_never_replace_the_new_queue() {
  storeOldQueue(3, 0);
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  while (!outbox.empty()) TEST_ASSERT_TRUE(outbox.pop());
  // As if power had failed before the old queue was erased.
  storeOldQueue(3, 0);
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(boot(after));
  TEST_ASSERT_TRUE(after.empty());
  after.eraseOldQueue();
  TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
}

// An update that does not start is rolled back. The older firmware then finds no queue in the old place,
// starts one from a new number, and the next update meets both.
void test_host_outbox_scans_made_after_a_rollback_join_the_queue() {
  for (long long cutAfter = -1; cutAfter <= 10; ++cutAfter) {
    host_nvs::reset();
    storeOldQueue(3, 0);
    OutboxStore first;
    TEST_ASSERT_TRUE(boot(first));
    storeOldQueue(2, 15, 5, 9000001);
    host_nvs::faults().writesBeforePowerCut = cutAfter;
    OutboxStore interrupted;
    (void)boot(interrupted);
    host_nvs::reboot();
    OutboxStore second;
    TEST_ASSERT_TRUE(boot(second));
    TEST_ASSERT_EQUAL_UINT32(5, second.size());
    const uint32_t sequences[] = {kFirstSequence, kFirstSequence + 1, kFirstSequence + 2, 9000001, 9000002};
    for (std::size_t offset = 0; offset < 5; ++offset) {
      DeviceEventRecord event;
      TEST_ASSERT_TRUE(second.peek(offset, event));
      TEST_ASSERT_EQUAL_UINT32(sequences[offset], event.sequence);
    }
    TEST_ASSERT_GREATER_OR_EQUAL_UINT32(kFirstSequence + 3 + kGap, second.nextSequence());
    second.eraseOldQueue();
    TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
  }
}

void test_host_outbox_scans_made_after_a_rollback_wait_for_room() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  for (std::size_t index = 0; index < OutboxStore::kCapacity - 1U; ++index) {
    TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, codeOf(index), 1) ==
                     OutboxStore::EnqueueResult::Queued);
  }
  storeOldQueue(2, 0, 5, 9000001);
  OutboxStore crowded;
  TEST_ASSERT_TRUE(boot(crowded));
  TEST_ASSERT_EQUAL_UINT32(OutboxStore::kCapacity - 1U, crowded.size());
  // Not taken over yet, so it must survive the confirmation too.
  crowded.eraseOldQueue();
  TEST_ASSERT_TRUE(oldPlaceHas("hdr"));
  TEST_ASSERT_TRUE(crowded.pop());
  OutboxStore roomy;
  TEST_ASSERT_TRUE(boot(roomy));
  TEST_ASSERT_EQUAL_UINT32(OutboxStore::kCapacity, roomy.size());
  roomy.eraseOldQueue();
  TEST_ASSERT_FALSE(oldPlaceHas("hdr"));
}

// The older firmware goes on with the queue it left, so the next update meets the first scans twice. The
// desktop drops a repeated id, but two different scans under one id would block or be lost.
void test_host_outbox_rollback_never_reuses_an_id() {
  storeOldQueue(3, 0);
  OutboxStore updated;
  TEST_ASSERT_TRUE(boot(updated));
  DeviceEventRecord early;
  TEST_ASSERT_TRUE(updated.enqueue(DeviceEventKind::InventoryAdjust, String("EARLY"), 1, &early) ==
                   OutboxStore::EnqueueResult::Queued);
  TEST_ASSERT_TRUE(oldPlaceHas("hdr"));
  storeOldQueue(5, 0);  // rolled back: two more scans
  OutboxStore again;
  TEST_ASSERT_TRUE(boot(again));
  TEST_ASSERT_EQUAL_UINT32(4 + 5, again.size());
  int sameNumber = 0;
  for (std::size_t offset = 0; offset < again.size(); ++offset) {
    DeviceEventRecord event;
    TEST_ASSERT_TRUE(again.peek(offset, event));
    if (event.sequence == early.sequence) ++sameNumber;
  }
  TEST_ASSERT_EQUAL_INT(1, sameNumber);
  // Taken over once, not at every start.
  OutboxStore later;
  TEST_ASSERT_TRUE(boot(later));
  TEST_ASSERT_EQUAL_UINT32(9, later.size());
}

// The operator gives up the damaged queue here, not the scans that older firmware left behind.
void test_host_outbox_repair_here_keeps_scans_of_older_firmware() {
  for (const bool headerLost : {false, true}) {
    host_nvs::reset();
    OutboxStore outbox;
    TEST_ASSERT_TRUE(boot(outbox));
    for (int index = 0; index < 2; ++index) {
      TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("HERE"), 1) ==
                       OutboxStore::EnqueueResult::Queued);
    }
    storeOldQueue(3, 0, 5, 9000001);
    Preferences prefs;
    TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
    if (headerLost) {
      TEST_ASSERT_EQUAL_UINT32(1, prefs.putBytes("hdr", "x", 1));
    } else {
      TEST_ASSERT_TRUE(prefs.remove("e0"));
    }
    OutboxStore damaged;
    TEST_ASSERT_FALSE(boot(damaged));
    std::size_t salvaged = 0;
    std::size_t dropped = 0;
    TEST_ASSERT_TRUE(damaged.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
    TEST_ASSERT_EQUAL_UINT32(headerLost ? 2 : 1, dropped);
    TEST_ASSERT_EQUAL_UINT32(headerLost ? 3 : 4, damaged.size());
  }
}

void test_host_outbox_full_queue_survives_a_reboot_and_a_repair() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(boot(outbox));
  for (std::size_t index = 0; index < OutboxStore::kCapacity; ++index) {
    TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, codeOf(index), 1) ==
                     OutboxStore::EnqueueResult::Queued);
  }
  host_nvs::reboot();
  OutboxStore full;
  TEST_ASSERT_TRUE(boot(full));
  TEST_ASSERT_TRUE(full.full());

  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
  TEST_ASSERT_TRUE(prefs.remove("e127"));
  OutboxStore damaged;
  TEST_ASSERT_FALSE(boot(damaged));
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(damaged.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(127, salvaged);
  TEST_ASSERT_EQUAL_UINT32(1, dropped);
  DeviceEventRecord last;
  TEST_ASSERT_TRUE(damaged.peek(126, last));
  TEST_ASSERT_EQUAL_STRING("C126", last.code.c_str());
}

void test_host_outbox_one_failed_write_during_the_move_loses_nothing() {
  // Device id, seven records and the header: any one of them can fail while the next works again.
  for (long long failed = 0; failed <= 12; ++failed) {
    host_nvs::reset();
    storeOldQueue(7, 12);
    host_nvs::faults().failOneWriteAfter = failed;
    OutboxStore interrupted;
    (void)boot(interrupted);
    host_nvs::reboot();
    OutboxStore recovered;
    TEST_ASSERT_TRUE(boot(recovered));
    expectOldScans(recovered, 7);
  }
}

void test_host_outbox_failed_lookups_do_not_hide_a_queue() {
  storeOldQueue(3, 0);
  OutboxStore moved;
  TEST_ASSERT_TRUE(boot(moved));
  for (int failed = 1; failed <= 2; ++failed) {
    host_nvs::faults().failLookups = failed;
    OutboxStore outbox;
    TEST_ASSERT_TRUE(boot(outbox));
    expectOldScans(outbox, 3);
    host_nvs::reboot();
  }
}

void test_host_outbox_old_place_that_cannot_open_refuses_scans() {
  storeOldQueue(3, 0);
  host_nvs::faults().failDefaultPartition = true;
  OutboxStore outbox;
  TEST_ASSERT_FALSE(boot(outbox));
  TEST_ASSERT_TRUE(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("NEW"), 1) ==
                   OutboxStore::EnqueueResult::StorageFailed);
  host_nvs::reboot();
  OutboxStore recovered;
  TEST_ASSERT_TRUE(boot(recovered));
  expectOldScans(recovered, 3);
}

void runHostOutboxMoveTests() {
  RUN_TEST(test_host_outbox_old_queue_moves_in_order_with_its_ids);
  RUN_TEST(test_host_outbox_old_queue_that_moves_twice_gets_new_numbers);
  RUN_TEST(test_host_outbox_repaired_old_queue_moves_too);
  RUN_TEST(test_host_outbox_empty_old_queue_keeps_its_sequence);
  RUN_TEST(test_host_outbox_power_cut_at_every_write_of_the_move_keeps_the_queue);
  RUN_TEST(test_host_outbox_old_queue_with_a_lost_record_waits_for_repair);
  RUN_TEST(test_host_outbox_power_cut_at_every_write_of_an_old_queue_repair);
  RUN_TEST(test_host_outbox_old_queue_with_a_damaged_header_waits_for_repair);
  RUN_TEST(test_host_outbox_leftovers_never_replace_the_new_queue);
  RUN_TEST(test_host_outbox_scans_made_after_a_rollback_join_the_queue);
  RUN_TEST(test_host_outbox_scans_made_after_a_rollback_wait_for_room);
  RUN_TEST(test_host_outbox_rollback_never_reuses_an_id);
  RUN_TEST(test_host_outbox_repair_here_keeps_scans_of_older_firmware);
  RUN_TEST(test_host_outbox_full_queue_survives_a_reboot_and_a_repair);
  RUN_TEST(test_host_outbox_one_failed_write_during_the_move_loses_nothing);
  RUN_TEST(test_host_outbox_failed_lookups_do_not_hide_a_queue);
  RUN_TEST(test_host_outbox_old_place_that_cannot_open_refuses_scans);
}
