// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Outbox durability tests (AGENTS.md section 7): real OutboxStore on the NVS stand-in, with
// write failures and power cuts at each write. A scan is never reported queued unless it
// survives a reboot, and a queued event is never lost or delivered twice.
#include <unity.h>

#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>

#include "Preferences.h"
#include "storage/outbox_store.h"

using namespace inventatory_scan;

void runHostOutboxDurabilityTests();

void test_host_outbox_fresh_device_starts_empty();
void test_host_outbox_survives_reboot_in_order();
void test_host_outbox_low_sequence_of_empty_queue_moves_past_stored_ids();
void test_host_outbox_queued_scans_keep_their_sequence_at_boot();
void test_host_outbox_new_device_id_waits_for_an_empty_queue();
void test_host_outbox_unsaved_device_id_queues_nothing();
void test_host_outbox_device_id_is_saved_before_the_first_scan();
void test_host_outbox_damaged_device_id_of_an_empty_queue_is_replaced();
void test_host_outbox_damaged_device_id_with_scans_waits_for_repair();
void test_host_outbox_persists_every_event_field();
void test_host_outbox_truncates_fields_to_their_storage_limits();
void test_host_outbox_rejects_invalid_scans_before_any_write();
void test_host_outbox_reports_full_queue_before_storage_errors();
void test_host_outbox_slot_write_failure_leaves_queue_unchanged();
void test_host_outbox_header_write_failure_keeps_new_event_out();
void test_host_outbox_power_cut_during_pop_keeps_event_queued();
void test_host_outbox_committed_pop_is_not_redelivered_after_power_cut();
void test_host_outbox_write_error_during_pop_keeps_event_queued();
void test_host_outbox_event_ids_are_not_reused_after_drain();
void test_host_outbox_wrap_around_keeps_order_across_reboot();
void test_host_outbox_lost_record_blocks_scans_until_repaired();
void test_host_outbox_repair_after_a_passing_failure_drops_nothing();
void test_host_outbox_repair_without_the_old_place_gives_up_nothing();
void test_host_outbox_sent_scans_leave_flash();
void test_host_outbox_repair_of_healthy_queue_reports_nothing_to_repair();
void test_host_outbox_namespace_too_long_refuses_scans();
void test_host_outbox_unrecognised_legacy_blob_is_never_destroyed();
void test_host_outbox_truncated_header_is_never_overwritten();
void test_host_outbox_power_cut_during_repair_does_not_duplicate_events();
void test_host_outbox_repair_survives_a_power_cut_at_every_write();

namespace {

constexpr char kNamespace[] = "inv_outbox";
constexpr char kDevice[] = "R1-TEST";

// Opens the outbox the way the firmware does at boot and loads the stored queue.
bool bootOutbox(OutboxStore& outbox) { return outbox.begin(kNamespace, kDevice) && outbox.load(); }

void expectEnqueue(OutboxStore::EnqueueResult expected, OutboxStore::EnqueueResult actual) {
  TEST_ASSERT_EQUAL_INT(static_cast<int>(expected), static_cast<int>(actual));
}

OutboxStore::EnqueueResult adjust(OutboxStore& outbox, const char* code, int value,
                                  DeviceEventRecord* created = nullptr) {
  return outbox.enqueue(DeviceEventKind::InventoryAdjust, String(code), value, created);
}

String codeAt(const OutboxStore& outbox, std::size_t offset) {
  DeviceEventRecord event;
  TEST_ASSERT_TRUE(outbox.peek(offset, event));
  return event.code;
}

void expectQueueCodes(const OutboxStore& outbox, const char* const* codes, std::size_t count) {
  TEST_ASSERT_EQUAL_UINT32(count, outbox.size());
  for (std::size_t index = 0; index < count; ++index) {
    TEST_ASSERT_EQUAL_STRING(codes[index], codeAt(outbox, index).c_str());
  }
}

// True when the key is in the queue's own partition or in the old place.
bool storedKey(const char* key) {
  Preferences current;
  Preferences old;
  return (current.begin(kNamespace, true, kOutboxPartition) && current.isKey(key)) ||
         (old.begin(kNamespace, true) && old.isKey(key));
}

}  // namespace

void test_host_outbox_fresh_device_starts_empty() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  TEST_ASSERT_EQUAL_UINT32(0, outbox.size());
  TEST_ASSERT_EQUAL_UINT32(1, outbox.nextSequence());
  TEST_ASSERT_TRUE(storedKey("hdr"));
}

void test_host_outbox_survives_reboot_in_order() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "B2", -1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "C3", 5));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A1", "B2", "C3"};
  expectQueueCodes(after, codes, 3);

  DeviceEventRecord event;
  TEST_ASSERT_TRUE(after.peek(1, event));
  TEST_ASSERT_EQUAL_INT(-1, event.value);
  TEST_ASSERT_EQUAL_UINT32(2, event.sequence);
  TEST_ASSERT_EQUAL_UINT32(4, after.nextSequence());
}

void test_host_outbox_low_sequence_of_empty_queue_moves_past_stored_ids() {
  // Older firmware numbered events from 1 and the desktop keeps those ids. An empty queue with
  // such a low number moves up to the given start, so new events never reuse a stored id.
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "B2", -1));
  TEST_ASSERT_TRUE(before.pop());
  TEST_ASSERT_TRUE(before.pop());
  TEST_ASSERT_EQUAL_UINT32(3, before.nextSequence());

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(after.begin(kNamespace, kDevice, 900000123U) && after.load());
  TEST_ASSERT_EQUAL_UINT32(0, after.size());
  TEST_ASSERT_EQUAL_UINT32(900000123U, after.nextSequence());

  // The raised number is persisted and survives a later boot.
  host_nvs::reboot();
  OutboxStore later;
  TEST_ASSERT_TRUE(later.begin(kNamespace, kDevice, 5U) && later.load());
  TEST_ASSERT_EQUAL_UINT32(900000123U, later.nextSequence());
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(later, "C3", 1, &created));
  TEST_ASSERT_EQUAL_UINT32(900000123U, created.sequence);
}

void test_host_outbox_queued_scans_keep_their_sequence_at_boot() {
  // Raised only when the queue is empty, so queued scans keep their ids.
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(after.begin(kNamespace, kDevice, 900000123U) && after.load());
  TEST_ASSERT_EQUAL_UINT32(1, after.size());
  TEST_ASSERT_EQUAL_UINT32(2, after.nextSequence());
}

void test_host_outbox_new_device_id_waits_for_an_empty_queue() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  DeviceEventRecord queued;
  TEST_ASSERT_TRUE(before.peek(0, queued));

  // Flashed with another id while a scan waits: the scan keeps its event id.
  host_nvs::reboot();
  OutboxStore renamed;
  TEST_ASSERT_TRUE(renamed.begin(kNamespace, "r1-new") && renamed.load());
  TEST_ASSERT_EQUAL_STRING(kDevice, renamed.deviceId().c_str());
  DeviceEventRecord kept;
  TEST_ASSERT_TRUE(renamed.peek(0, kept));
  TEST_ASSERT_EQUAL_STRING(queued.eventId.c_str(), kept.eventId.c_str());
  TEST_ASSERT_TRUE(renamed.pop());

  // With the queue empty, the next boot takes the new id.
  host_nvs::reboot();
  OutboxStore drained;
  TEST_ASSERT_TRUE(drained.begin(kNamespace, "r1-new") && drained.load());
  TEST_ASSERT_EQUAL_STRING("r1-new", drained.deviceId().c_str());
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(drained, "A1", 2));
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  TEST_ASSERT_EQUAL_STRING("r1-new", after.deviceId().c_str());
}

void test_host_outbox_unsaved_device_id_queues_nothing() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, "r1-new"));
  host_nvs::faults().failWrites = true;
  TEST_ASSERT_TRUE(outbox.load());
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "A1", 2));
  host_nvs::faults() = host_nvs::Faults{};
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A1", 2));
}

// Only the write of the new id fails, at the start. A scan stored under an id that is not saved would get
// another number after the next start, and count twice.
void test_host_outbox_device_id_is_saved_before_the_first_scan() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, "r1-new"));
  host_nvs::faults().failOneWriteAfter = 0;
  TEST_ASSERT_TRUE(outbox.load());
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A1", 2, &created));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  DeviceEventRecord kept;
  TEST_ASSERT_TRUE(after.peek(0, kept));
  TEST_ASSERT_EQUAL_STRING(created.eventId.c_str(), kept.eventId.c_str());
}

// There, but unreadable however often it is asked for.
void damageStoredDeviceId() { host_nvs::storage().at("outbox/inv_outbox").at("device").clear(); }

void test_host_outbox_damaged_device_id_of_an_empty_queue_is_replaced() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  damageStoredDeviceId();
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A1", 2));
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(after.begin(kNamespace, "r1-new") && after.load());
  TEST_ASSERT_EQUAL_STRING(kDevice, after.deviceId().c_str());
}

void test_host_outbox_damaged_device_id_with_scans_waits_for_repair() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  damageStoredDeviceId();
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, kDevice));
  TEST_ASSERT_FALSE(outbox.load());
  TEST_ASSERT_TRUE(outbox.unreadable());

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::RepairResult::Repaired),
                        static_cast<int>(outbox.repair(salvaged, dropped)));
  TEST_ASSERT_EQUAL_UINT32(1, salvaged);
  TEST_ASSERT_EQUAL_UINT32(0, dropped);
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A2", 1));
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A1", "A2"};
  expectQueueCodes(after, codes, 2);
}

void test_host_outbox_persists_every_event_field() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued,
                before.enqueue(DeviceEventKind::InventoryReceive, String("  TPS7A2033PDBVR  "), -4, &created,
                               String("Texas Instruments"), String("MPN123"), String("Name 1")));
  TEST_ASSERT_EQUAL_STRING("TPS7A2033PDBVR", created.code.c_str());

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  DeviceEventRecord event;
  TEST_ASSERT_TRUE(after.peek(0, event));
  TEST_ASSERT_TRUE(event.kind == DeviceEventKind::InventoryReceive);
  TEST_ASSERT_EQUAL_INT(-4, event.value);
  TEST_ASSERT_EQUAL_STRING("TPS7A2033PDBVR", event.code.c_str());
  TEST_ASSERT_EQUAL_STRING("Texas Instruments", event.manufacturer.c_str());
  TEST_ASSERT_EQUAL_STRING("MPN123", event.manufacturerPartNumber.c_str());
  TEST_ASSERT_EQUAL_STRING("Name 1", event.encodedPartName.c_str());
  // The desktop deduplicates on event id, so it must survive reboot unchanged.
  TEST_ASSERT_EQUAL_STRING(created.eventId.c_str(), event.eventId.c_str());
}

void test_host_outbox_truncates_fields_to_their_storage_limits() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  String longManufacturer;
  for (int index = 0; index < 60; ++index) longManufacturer += 'M';
  expectEnqueue(OutboxStore::EnqueueResult::Queued,
                outbox.enqueue(DeviceEventKind::InventoryAdjust, String("X1"), 1, nullptr, longManufacturer));

  DeviceEventRecord event;
  TEST_ASSERT_TRUE(outbox.peek(0, event));
  // The manufacturer slot holds 48 bytes including the terminator: 47 characters survive.
  TEST_ASSERT_EQUAL_UINT32(47, event.manufacturer.length());
}

void test_host_outbox_rejects_invalid_scans_before_any_write() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  // With every write failing, any result but Rejected means NVS was touched first.
  host_nvs::faults().failWrites = true;
  expectEnqueue(OutboxStore::EnqueueResult::Rejected, adjust(outbox, "", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Rejected, adjust(outbox, "   ", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Rejected, adjust(outbox, "X1", 0));
  String tooLong;
  for (int index = 0; index < 65; ++index) tooLong += 'A';
  expectEnqueue(OutboxStore::EnqueueResult::Rejected, adjust(outbox, tooLong.c_str(), 1));
  host_nvs::faults() = host_nvs::Faults{};

  TEST_ASSERT_EQUAL_UINT32(0, outbox.size());
  String longest;
  for (int index = 0; index < 64; ++index) longest += 'A';
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, longest.c_str(), 1));
}

void test_host_outbox_reports_full_queue_before_storage_errors() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  for (std::size_t index = 0; index < OutboxStore::kCapacity; ++index) {
    char code[16];
    snprintf(code, sizeof(code), "Q%03u", static_cast<unsigned>(index));
    expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, code, 1));
  }
  TEST_ASSERT_TRUE(outbox.full());

  host_nvs::faults().failWrites = true;
  expectEnqueue(OutboxStore::EnqueueResult::QueueFull, adjust(outbox, "ONE-MORE", 1));
  host_nvs::faults() = host_nvs::Faults{};
  TEST_ASSERT_EQUAL_UINT32(OutboxStore::kCapacity, outbox.size());
}

void test_host_outbox_slot_write_failure_leaves_queue_unchanged() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));

  host_nvs::faults().writesBeforePowerCut = 0;
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "B", 1));
  // Nothing was committed, so the sequence number was not used up.
  TEST_ASSERT_EQUAL_UINT32(1, outbox.size());
  TEST_ASSERT_EQUAL_UINT32(2, outbox.nextSequence());

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A"};
  expectQueueCodes(after, codes, 1);
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(after, "B", 1, &created));
  TEST_ASSERT_EQUAL_UINT32(2, created.sequence);
}

void test_host_outbox_header_write_failure_keeps_new_event_out() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));

  // The slot write for B lands but the header write is cut. The header is the commit point,
  // so B must not appear after reboot.
  host_nvs::faults().writesBeforePowerCut = 1;
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "B", 1));
  TEST_ASSERT_EQUAL_UINT32(1, outbox.size());

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A"};
  expectQueueCodes(after, codes, 1);
  TEST_ASSERT_EQUAL_UINT32(2, after.nextSequence());

  // The orphaned slot is reclaimed by the next scan, which then sits where "B" was.
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(after, "C", 1, &created));
  TEST_ASSERT_EQUAL_UINT32(2, created.sequence);
  const char* const next[] = {"A", "C"};
  expectQueueCodes(after, next, 2);
}

void test_host_outbox_power_cut_during_pop_keeps_event_queued() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "B", 1));

  host_nvs::faults().writesBeforePowerCut = 0;
  TEST_ASSERT_FALSE(outbox.pop());
  TEST_ASSERT_EQUAL_UINT32(2, outbox.size());

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A", "B"};
  expectQueueCodes(after, codes, 2);
}

void test_host_outbox_committed_pop_is_not_redelivered_after_power_cut() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "B", 1));

  // The header write commits the pop; the slot erase after it is cut off.
  host_nvs::faults().writesBeforePowerCut = 1;
  TEST_ASSERT_TRUE(outbox.acceptPrefix(1, 3));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"B"};
  expectQueueCodes(after, codes, 1);
  TEST_ASSERT_EQUAL_UINT16(3, after.desktopPending());
  // The payload of "A" is left behind, unreferenced; that is safe by design.
  TEST_ASSERT_TRUE(storedKey("e0"));
}

void test_host_outbox_write_error_during_pop_keeps_event_queued() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));

  host_nvs::faults().failWrites = true;
  TEST_ASSERT_FALSE(outbox.acceptPrefix(1, 7));
  TEST_ASSERT_EQUAL_UINT16(0, outbox.desktopPending());
  TEST_ASSERT_FALSE(outbox.pop());
  host_nvs::faults() = host_nvs::Faults{};
  TEST_ASSERT_EQUAL_UINT32(1, outbox.size());
  TEST_ASSERT_EQUAL_STRING("A", codeAt(outbox, 0).c_str());
}

void test_host_outbox_event_ids_are_not_reused_after_drain() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "B", 1));
  DeviceEventRecord first;
  DeviceEventRecord second;
  TEST_ASSERT_TRUE(before.pop(&first));
  TEST_ASSERT_TRUE(before.pop(&second));
  TEST_ASSERT_TRUE(before.empty());

  // After the queue drains and the device reboots, new scans must get fresh ids.
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  DeviceEventRecord created;
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(after, "C", 1, &created));
  TEST_ASSERT_EQUAL_UINT32(3, created.sequence);
  TEST_ASSERT_TRUE(strcmp(created.eventId.c_str(), first.eventId.c_str()) != 0);
  TEST_ASSERT_TRUE(strcmp(created.eventId.c_str(), second.eventId.c_str()) != 0);
}

void test_host_outbox_wrap_around_keeps_order_across_reboot() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  const auto add = [&outbox](std::size_t number) {
    expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, String(static_cast<unsigned>(number)).c_str(), 1));
  };
  constexpr std::size_t kLeft = 6;
  constexpr std::size_t kAdded = 6;
  for (std::size_t number = 1; number <= OutboxStore::kCapacity; ++number) add(number);
  for (std::size_t index = 0; index < OutboxStore::kCapacity - kLeft; ++index) TEST_ASSERT_TRUE(outbox.pop());
  // Six more scans reuse the slots at the start of the ring.
  for (std::size_t number = 1; number <= kAdded; ++number) add(OutboxStore::kCapacity + number);

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  TEST_ASSERT_EQUAL_UINT32(kLeft + kAdded, after.size());
  for (std::size_t index = 0; index < after.size(); ++index) {
    const std::size_t number = OutboxStore::kCapacity - kLeft + 1U + index;
    DeviceEventRecord event;
    TEST_ASSERT_TRUE(after.peek(index, event));
    TEST_ASSERT_EQUAL_UINT32(number, event.sequence);
    TEST_ASSERT_EQUAL_STRING(String(static_cast<unsigned>(number)).c_str(), event.code.c_str());
  }
}

void test_host_outbox_lost_record_blocks_scans_until_repaired() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "B", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "C", 1));

  // Simulate a record that disappeared from NVS while the header still counts it.
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
  TEST_ASSERT_TRUE(prefs.remove("e1"));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_FALSE(bootOutbox(after));
  TEST_ASSERT_TRUE(after.unreadable());
  // Lookups and results still work: an answer that takes no scan is accepted, one that takes a scan is not.
  TEST_ASSERT_TRUE(after.acceptPrefix(0, 2));
  TEST_ASSERT_FALSE(after.acceptPrefix(1, 0));
  // A scan must never be reported as queued while its queue cannot be read.
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(after, "D", 1));

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(after.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(2, salvaged);
  TEST_ASSERT_EQUAL_UINT32(1, dropped);
  TEST_ASSERT_FALSE(after.unreadable());
  const char* const repaired[] = {"A", "C"};
  expectQueueCodes(after, repaired, 2);
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(after, "D", 1));

  host_nvs::reboot();
  OutboxStore rebooted;
  TEST_ASSERT_TRUE(bootOutbox(rebooted));
  const char* const persisted[] = {"A", "C", "D"};
  expectQueueCodes(rebooted, persisted, 3);
}

void test_host_outbox_repair_after_a_passing_failure_drops_nothing() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, kDevice));
  // The header can be read, its scan cannot.
  host_nvs::faults().failReadsAfter = 3;
  TEST_ASSERT_FALSE(outbox.load());
  TEST_ASSERT_TRUE(outbox.unreadable());

  host_nvs::reboot();
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::RepairResult::NothingToRepair),
                        static_cast<int>(outbox.repair(salvaged, dropped)));
  // Only the header, see OutboxStore::reload().
  TEST_ASSERT_EQUAL_INT(1, static_cast<int>(host_nvs::writes()));
  const char* const codes[] = {"A1"};
  expectQueueCodes(outbox, codes, 1);
}

// The old place shares its partition with the pairing. When it does not open, nothing may be given up.
void test_host_outbox_repair_without_the_old_place_gives_up_nothing() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootOutbox(before));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(before, "A1", 2));
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(outbox.begin(kNamespace, kDevice));
  host_nvs::losePage("outbox", false);
  host_nvs::faults().failDefaultPartition = true;
  TEST_ASSERT_FALSE(outbox.load());
  TEST_ASSERT_TRUE(outbox.unreadable());

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::RepairResult::StorageFailed),
                        static_cast<int>(outbox.repair(salvaged, dropped)));
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  const char* const codes[] = {"A1"};
  expectQueueCodes(after, codes, 1);
}

void test_host_outbox_sent_scans_leave_flash() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  const auto entries = [] { return host_nvs::storage().at("outbox/inv_outbox").size(); };
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A1", 2));
  const auto withOneScan = entries();
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A2", 2));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A3", 2));
  TEST_ASSERT_TRUE(outbox.acceptPrefix(3, 0));
  TEST_ASSERT_EQUAL_UINT32(withOneScan - 1, entries());
}

void test_host_outbox_repair_of_healthy_queue_reports_nothing_to_repair() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));

  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(after.repair(salvaged, dropped) == OutboxStore::RepairResult::NothingToRepair);
  TEST_ASSERT_EQUAL_UINT32(1, after.size());
}

void test_host_outbox_namespace_too_long_refuses_scans() {
  OutboxStore outbox;
  // Seventeen characters: NVS rejects the namespace, so nothing can be stored.
  TEST_ASSERT_FALSE(outbox.begin("inv_outbox_long_1", kDevice));
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "A", 1));
  TEST_ASSERT_EQUAL_UINT32(0, outbox.freeStorageEntries());
}

void test_host_outbox_unrecognised_legacy_blob_is_never_destroyed() {
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace));
  const std::uint8_t unknown[7] = {1, 2, 3, 4, 5, 6, 7};
  TEST_ASSERT_EQUAL_UINT32(sizeof(unknown), prefs.putBytes("state", unknown, sizeof(unknown)));

  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "A", 1));
  // The blob may be the only copy of a queue: keep it and write no new queue over it.
  TEST_ASSERT_TRUE(storedKey("state"));
  TEST_ASSERT_FALSE(storedKey("hdr"));
}

void test_host_outbox_truncated_header_is_never_overwritten() {
  const std::uint8_t damaged[1] = {0x5A};
  {
    Preferences prefs;
    TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
    TEST_ASSERT_EQUAL_UINT32(sizeof(damaged), prefs.putBytes("hdr", damaged, sizeof(damaged)));
  }

  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::StorageFailed, adjust(outbox, "A", 1));
  // Clearing or rewriting the namespace here would destroy whatever it still holds.
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, true, kOutboxPartition));
  TEST_ASSERT_EQUAL_UINT32(sizeof(damaged), prefs.getBytesLength("hdr"));
}

// Queues A, B, C, then removes B's record while the header still counts it. Leaves the device
// rebooted with the queue unreadable.
void buildDamagedQueue() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootOutbox(outbox));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "A", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "B", 1));
  expectEnqueue(OutboxStore::EnqueueResult::Queued, adjust(outbox, "C", 1));
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
  TEST_ASSERT_TRUE(prefs.remove("e1"));
  host_nvs::reboot();
}

void test_host_outbox_power_cut_during_repair_does_not_duplicate_events() {
  buildDamagedQueue();
  OutboxStore damaged;
  TEST_ASSERT_FALSE(bootOutbox(damaged));
  // Power is cut before the header commit. The old header still points at untouched slots,
  // so the queue is unreadable, not wrong.
  host_nvs::faults().writesBeforePowerCut = 2;
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(damaged.repair(salvaged, dropped) == OutboxStore::RepairResult::StorageFailed);

  host_nvs::reboot();
  OutboxStore rebooted;
  TEST_ASSERT_FALSE(bootOutbox(rebooted));
  TEST_ASSERT_TRUE(rebooted.unreadable());

  // A second repair completes the job, and each salvaged event is queued exactly once.
  TEST_ASSERT_TRUE(rebooted.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  const char* const once[] = {"A", "C"};
  expectQueueCodes(rebooted, once, 2);
  host_nvs::reboot();
  OutboxStore after;
  TEST_ASSERT_TRUE(bootOutbox(after));
  expectQueueCodes(after, once, 2);
}

void test_host_outbox_repair_survives_a_power_cut_at_every_write() {
  // Cuts power at each write repair() makes. After reboot the queue either needs repair or
  // holds A and C exactly once.
  const char* const once[] = {"A", "C"};
  for (long long cutAfter = 0; cutAfter <= 40; ++cutAfter) {
    host_nvs::reset();
    buildDamagedQueue();
    OutboxStore damaged;
    TEST_ASSERT_FALSE(bootOutbox(damaged));
    host_nvs::faults().writesBeforePowerCut = cutAfter;
    std::size_t salvaged = 0;
    std::size_t dropped = 0;
    damaged.repair(salvaged, dropped);

    host_nvs::reboot();
    OutboxStore rebooted;
    if (!bootOutbox(rebooted)) {
      TEST_ASSERT_TRUE(rebooted.unreadable());
      TEST_ASSERT_TRUE(rebooted.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
    }
    expectQueueCodes(rebooted, once, 2);
  }
}

void runHostOutboxDurabilityTests() {
  RUN_TEST(test_host_outbox_fresh_device_starts_empty);
  RUN_TEST(test_host_outbox_survives_reboot_in_order);
  RUN_TEST(test_host_outbox_low_sequence_of_empty_queue_moves_past_stored_ids);
  RUN_TEST(test_host_outbox_queued_scans_keep_their_sequence_at_boot);
  RUN_TEST(test_host_outbox_new_device_id_waits_for_an_empty_queue);
  RUN_TEST(test_host_outbox_unsaved_device_id_queues_nothing);
  RUN_TEST(test_host_outbox_device_id_is_saved_before_the_first_scan);
  RUN_TEST(test_host_outbox_damaged_device_id_of_an_empty_queue_is_replaced);
  RUN_TEST(test_host_outbox_damaged_device_id_with_scans_waits_for_repair);
  RUN_TEST(test_host_outbox_persists_every_event_field);
  RUN_TEST(test_host_outbox_truncates_fields_to_their_storage_limits);
  RUN_TEST(test_host_outbox_rejects_invalid_scans_before_any_write);
  RUN_TEST(test_host_outbox_reports_full_queue_before_storage_errors);
  RUN_TEST(test_host_outbox_slot_write_failure_leaves_queue_unchanged);
  RUN_TEST(test_host_outbox_header_write_failure_keeps_new_event_out);
  RUN_TEST(test_host_outbox_power_cut_during_pop_keeps_event_queued);
  RUN_TEST(test_host_outbox_committed_pop_is_not_redelivered_after_power_cut);
  RUN_TEST(test_host_outbox_write_error_during_pop_keeps_event_queued);
  RUN_TEST(test_host_outbox_event_ids_are_not_reused_after_drain);
  RUN_TEST(test_host_outbox_wrap_around_keeps_order_across_reboot);
  RUN_TEST(test_host_outbox_lost_record_blocks_scans_until_repaired);
  RUN_TEST(test_host_outbox_repair_after_a_passing_failure_drops_nothing);
  RUN_TEST(test_host_outbox_repair_without_the_old_place_gives_up_nothing);
  RUN_TEST(test_host_outbox_sent_scans_leave_flash);
  RUN_TEST(test_host_outbox_repair_of_healthy_queue_reports_nothing_to_repair);
  RUN_TEST(test_host_outbox_namespace_too_long_refuses_scans);
  RUN_TEST(test_host_outbox_unrecognised_legacy_blob_is_never_destroyed);
  RUN_TEST(test_host_outbox_truncated_header_is_never_overwritten);
  RUN_TEST(test_host_outbox_power_cut_during_repair_does_not_duplicate_events);
  RUN_TEST(test_host_outbox_repair_survives_a_power_cut_at_every_write);
}
