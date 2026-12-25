// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Outbox recovery tests: unreadable headers (e.g. after an OTA rollback), operator-confirmed
// discard, the random fresh sequence start, and range-checking (never clamping) header fields.
#include <unity.h>

#include <cstdint>
#include <cstring>
#include <string>

#include "InventatoryScanOutbox.h"
#include "Preferences.h"
#include "storage/outbox_store.h"

using namespace inventatory_scan;

void runHostOutboxRecoveryTests();

void test_host_outbox_fresh_sequence_start_is_odd_nonzero_and_bounded();
void test_host_outbox_header_field_rule_rejects_out_of_range_values();
void test_host_outbox_new_outbox_starts_at_the_given_sequence();
void test_host_outbox_erased_outbox_does_not_reuse_event_ids();
void test_host_outbox_out_of_range_head_is_refused_not_clamped();
void test_host_outbox_header_without_the_magic_is_refused();
void test_host_outbox_foreign_header_with_scans_is_refused_and_kept_intact();
void test_host_outbox_empty_foreign_header_is_adopted_and_keeps_its_sequence();
void test_host_outbox_empty_foreign_header_without_a_sequence_is_refused_and_kept();
void test_host_outbox_failed_adoption_keeps_the_header_and_retries_at_next_boot();
void test_host_outbox_operator_discard_recovers_a_foreign_header();
void test_host_outbox_first_scan_after_a_discard_keeps_its_id();
void test_host_outbox_operator_discard_removes_an_unrecognised_legacy_blob();
void test_host_outbox_repair_with_a_failed_read_keeps_the_device_id_of_the_scans();
void test_host_outbox_without_a_header_finds_its_scans_across_the_wrap();
void test_host_outbox_without_a_header_never_reuses_the_number_of_a_lost_scan();
void test_host_outbox_without_a_header_asks_when_a_scan_is_missing();
void test_host_outbox_without_a_header_uses_the_finished_copy_of_a_repair();
void test_host_outbox_without_a_header_uses_the_whole_set_after_a_second_repair();
void test_host_outbox_without_a_header_waits_for_flash_that_answers();
void test_host_outbox_copy_never_splits_a_utf8_sequence();

namespace {

constexpr char kNamespace[] = "inv_outbox";
constexpr char kDevice[] = "R1-TEST";
constexpr uint32_t kMagic = 0x48534f51UL;

// Mirrors the stored header so tests can damage single fields.
struct RawHeader {
  uint32_t magic;
  uint16_t version;
  uint16_t count;
  uint16_t head;
  uint16_t reserved;
  uint32_t nextSequence;
  uint32_t takenOverEnd;
};
static_assert(sizeof(RawHeader) == 20, "RawHeader must match the stored header");

void storeRawHeader(const RawHeader& header) {
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false, kOutboxPartition));
  TEST_ASSERT_EQUAL_UINT32(sizeof(header), prefs.putBytes("hdr", &header, sizeof(header)));
}

RawHeader readRawHeader() {
  RawHeader header{};
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, true, kOutboxPartition));
  TEST_ASSERT_EQUAL_UINT32(sizeof(header), prefs.getBytes("hdr", &header, sizeof(header)));
  return header;
}

// Returns the number of bytes stored under "hdr", copied into the buffer.
std::size_t storedHeaderBytes(uint8_t (&out)[sizeof(RawHeader)]) {
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, true, kOutboxPartition));
  return prefs.getBytes("hdr", out, sizeof(out));
}

// True when the key is in the queue's own partition or in the old place.
bool storedKey(const char* key) {
  Preferences current;
  Preferences old;
  return (current.begin(kNamespace, true, kOutboxPartition) && current.isKey(key)) ||
         (old.begin(kNamespace, true) && old.isKey(key));
}

bool bootWithSeed(OutboxStore& outbox, uint32_t freshSequenceStart) {
  return outbox.begin(kNamespace, kDevice, freshSequenceStart) && outbox.load();
}

void expectQueued(OutboxStore& outbox, const char* code) {
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::Queued),
                        static_cast<int>(outbox.enqueue(DeviceEventKind::InventoryAdjust, String(code), 1)));
}

host_nvs::Namespace& stored() { return host_nvs::storage()["outbox/inv_outbox"]; }

std::string waiting(const OutboxStore& outbox) {
  std::string codes;
  DeviceEventRecord event;
  for (std::size_t offset = 0; outbox.peek(offset, event); ++offset) codes += event.code.c_str();
  return codes;
}

// The scanner is off after it.
uint32_t storeScans(const std::string& codes, int sentBefore = 0) {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 1000001U));
  while (sentBefore-- > 0) {
    expectQueued(outbox, "sent");
    TEST_ASSERT_TRUE(outbox.acceptPrefix(1, 0));
  }
  for (const char code : codes) expectQueued(outbox, std::string(1, code).c_str());
  return outbox.nextSequence();
}

}  // namespace

void test_host_outbox_fresh_sequence_start_is_odd_nonzero_and_bounded() {
  const uint32_t samples[] = {0U, 1U, 2U, 0x7FFFFFFFU, 0x80000000U, 0xFFFFFFFFU, 0x12345678U};
  for (const uint32_t entropy : samples) {
    const uint32_t start = freshOutboxSequenceStart(entropy);
    TEST_ASSERT_EQUAL_UINT32(1U, start & 1U);
    TEST_ASSERT_TRUE(start >= 1U);
    TEST_ASSERT_TRUE(start < 0x80000000U);
  }
  // The start must follow the entropy, or every device would begin at the same id.
  TEST_ASSERT_EQUAL_UINT32(0x12345679U, freshOutboxSequenceStart(0x12345678U));
  TEST_ASSERT_EQUAL_UINT32(0x12345679U, freshOutboxSequenceStart(0x92345678U));
  TEST_ASSERT_EQUAL_UINT32(1U, freshOutboxSequenceStart(0x80000000U));
  TEST_ASSERT_TRUE(freshOutboxSequenceStart(0x11111111U) != freshOutboxSequenceStart(0x22222222U));
}

void test_host_outbox_header_field_rule_rejects_out_of_range_values() {
  TEST_ASSERT_TRUE(outboxHeaderFieldsValid(0, 0, 1, 16));
  TEST_ASSERT_TRUE(outboxHeaderFieldsValid(15, 16, 1, 16));
  TEST_ASSERT_FALSE(outboxHeaderFieldsValid(16, 0, 1, 16));
  TEST_ASSERT_FALSE(outboxHeaderFieldsValid(0, 17, 1, 16));
  TEST_ASSERT_FALSE(outboxHeaderFieldsValid(0, 0, 0, 16));
  TEST_ASSERT_FALSE(outboxHeaderFieldsValid(0, 0, 1, 0));
}

void test_host_outbox_new_outbox_starts_at_the_given_sequence() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 0x1001U));
  TEST_ASSERT_EQUAL_UINT32(0x1001U, outbox.nextSequence());

  DeviceEventRecord created;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::Queued),
                        static_cast<int>(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("A"), 1, &created)));
  TEST_ASSERT_EQUAL_STRING("R1-TEST-4097", created.eventId.c_str());
}

void test_host_outbox_erased_outbox_does_not_reuse_event_ids() {
  // First life of the outbox: three events, all with ids below 4100.
  OutboxStore first;
  TEST_ASSERT_TRUE(bootWithSeed(first, 0x1001U));
  expectQueued(first, "A");
  expectQueued(first, "B");
  expectQueued(first, "C");
  DeviceEventRecord issued[3];
  for (std::size_t offset = 0; offset < 3; ++offset) TEST_ASSERT_TRUE(first.peek(offset, issued[offset]));

  // Erased flash: NVS is gone and the device boots with a new random start.
  host_nvs::reset();
  host_nvs::reboot();

  OutboxStore second;
  TEST_ASSERT_TRUE(bootWithSeed(second, 0x5555U));
  DeviceEventRecord reissued;
  TEST_ASSERT_FALSE(second.peek(0, reissued));
  DeviceEventRecord created;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::Queued),
                        static_cast<int>(second.enqueue(DeviceEventKind::InventoryAdjust, String("D"), 1, &created)));
  for (const auto& old : issued) TEST_ASSERT_TRUE(created.eventId != old.eventId);
  TEST_ASSERT_EQUAL_STRING("R1-TEST-21845", created.eventId.c_str());
}

void test_host_outbox_out_of_range_head_is_refused_not_clamped() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 1U));
  expectQueued(outbox, "A");
  expectQueued(outbox, "B");

  RawHeader damaged = readRawHeader();
  damaged.head = OutboxStore::kCapacity;  // one past the last slot: refuse, do not clamp
  storeRawHeader(damaged);
  uint8_t before[sizeof(RawHeader)] = {};
  TEST_ASSERT_EQUAL_UINT32(sizeof(before), storedHeaderBytes(before));

  host_nvs::reboot();
  OutboxStore reloaded;
  TEST_ASSERT_FALSE(bootWithSeed(reloaded, 1U));
  TEST_ASSERT_TRUE(reloaded.unreadable());
  TEST_ASSERT_EQUAL_UINT32(0, reloaded.size());

  uint8_t after[sizeof(RawHeader)] = {};
  TEST_ASSERT_EQUAL_UINT32(sizeof(after), storedHeaderBytes(after));
  TEST_ASSERT_EQUAL_MEMORY(before, after, sizeof(before));
}

void test_host_outbox_header_without_the_magic_is_refused() {
  storeRawHeader(RawHeader{0x12345678UL, 5, 0, 0, 0, 1, 0});
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 1U));
  TEST_ASSERT_TRUE(outbox.unreadable());
}

void test_host_outbox_foreign_header_with_scans_is_refused_and_kept_intact() {
  // Foreign header (version 7) still listing a scan, as left by an OTA rollback. Version 6 is
  // the alternate slot set this firmware reads, so 7 is foreign.
  storeRawHeader(RawHeader{kMagic, 7, 1, 0, 0, 1, 0});

  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 1U));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::StorageFailed),
                        static_cast<int>(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("X"), 1)));
  // Nothing is written over the foreign header.
  TEST_ASSERT_EQUAL_UINT16(7, readRawHeader().version);
}

void test_host_outbox_empty_foreign_header_is_adopted_and_keeps_its_sequence() {
  // Foreign header with no scans, as an update leaves it. Nothing is lost, so this layout's empty
  // header replaces it and the event sequence carries on: no event id is issued twice.
  OutboxStore first;
  TEST_ASSERT_TRUE(bootWithSeed(first, 0x1001U));
  const uint16_t current = readRawHeader().version;
  storeRawHeader(RawHeader{kMagic, static_cast<uint16_t>(current + 2U), 0, 0, 0, 0x4001U, 0});

  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 0x9001U));
  TEST_ASSERT_FALSE(outbox.unreadable());
  TEST_ASSERT_EQUAL_UINT32(0, outbox.size());
  TEST_ASSERT_EQUAL_UINT32(0x4001U, outbox.nextSequence());
  TEST_ASSERT_EQUAL_UINT16(current, readRawHeader().version);

  expectQueued(outbox, "A");
  DeviceEventRecord event;
  TEST_ASSERT_TRUE(outbox.peek(0, event));
  TEST_ASSERT_EQUAL_STRING("R1-TEST-16385", event.eventId.c_str());
}

void test_host_outbox_empty_foreign_header_without_a_sequence_is_refused_and_kept() {
  // Without an event sequence the header cannot continue safely, so it is kept.
  storeRawHeader(RawHeader{kMagic, 7, 0, 0, 0, 0, 0});

  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 1U));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_EQUAL_UINT16(7, readRawHeader().version);
}

void test_host_outbox_failed_adoption_keeps_the_header_and_retries_at_next_boot() {
  // If the replacement header cannot be written, the old one stays and the next boot retries.
  storeRawHeader(RawHeader{kMagic, 7, 0, 0, 0, 0x4001U, 0});

  host_nvs::faults().failWrites = true;
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 0x9001U));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_EQUAL_UINT16(7, readRawHeader().version);

  host_nvs::reboot();
  OutboxStore retried;
  TEST_ASSERT_TRUE(bootWithSeed(retried, 0x9001U));
  TEST_ASSERT_FALSE(retried.unreadable());
  TEST_ASSERT_EQUAL_UINT32(0x4001U, retried.nextSequence());
}

void test_host_outbox_operator_discard_recovers_a_foreign_header() {
  OutboxStore before;
  TEST_ASSERT_TRUE(bootWithSeed(before, 0x3001U));
  expectQueued(before, "A");
  expectQueued(before, "B");
  RawHeader foreign = readRawHeader();
  foreign.version = 7;
  storeRawHeader(foreign);

  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 0x5001U));
  TEST_ASSERT_TRUE(outbox.unreadable());

  // Nothing is salvageable from a header this firmware cannot locate, so both records are dropped.
  std::size_t salvaged = 99;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(0, salvaged);
  TEST_ASSERT_EQUAL_UINT32(2, dropped);
  TEST_ASSERT_FALSE(outbox.unreadable());
  TEST_ASSERT_EQUAL_UINT32(0x5001U, outbox.nextSequence());

  // The new queue survives a reboot.
  expectQueued(outbox, "C");
  host_nvs::reboot();
  OutboxStore rebooted;
  TEST_ASSERT_TRUE(bootWithSeed(rebooted, 0x7001U));
  TEST_ASSERT_EQUAL_UINT32(1, rebooted.size());
  DeviceEventRecord event;
  TEST_ASSERT_TRUE(rebooted.peek(0, event));
  TEST_ASSERT_EQUAL_STRING("C", event.code.c_str());
  TEST_ASSERT_EQUAL_STRING("R1-TEST-20481", event.eventId.c_str());
}

// The PC knows a scan by its id. If the name of the discarded queue stayed in flash, the scan would get another id at the
// next start, and count twice.
void test_host_outbox_first_scan_after_a_discard_keeps_its_id() {
  OutboxStore before;
  TEST_ASSERT_TRUE(before.begin(kNamespace, "R1-OLD") && before.load());
  expectQueued(before, "A");
  RawHeader foreign = readRawHeader();
  foreign.version = 7;
  storeRawHeader(foreign);

  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 0x5001U));
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  expectQueued(outbox, "B");
  DeviceEventRecord sent;
  TEST_ASSERT_TRUE(outbox.peek(0, sent));

  host_nvs::reboot();
  OutboxStore rebooted;
  TEST_ASSERT_TRUE(bootWithSeed(rebooted, 0x7001U));
  DeviceEventRecord sentAgain;
  TEST_ASSERT_TRUE(rebooted.peek(0, sentAgain));
  TEST_ASSERT_EQUAL_STRING(sent.eventId.c_str(), sentAgain.eventId.c_str());
}

void test_host_outbox_operator_discard_removes_an_unrecognised_legacy_blob() {
  // Blob of a size no layout uses. Kept until discard is confirmed: it may be the only copy.
  Preferences prefs;
  TEST_ASSERT_TRUE(prefs.begin(kNamespace, false));
  const uint8_t unknown[7] = {1, 2, 3, 4, 5, 6, 7};
  TEST_ASSERT_EQUAL_UINT32(sizeof(unknown), prefs.putBytes("state", unknown, sizeof(unknown)));

  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 0x3001U));
  TEST_ASSERT_TRUE(outbox.unreadable());
  TEST_ASSERT_TRUE(storedKey("state"));
  TEST_ASSERT_FALSE(storedKey("hdr"));

  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_FALSE(storedKey("state"));
  TEST_ASSERT_TRUE(storedKey("hdr"));
  expectQueued(outbox, "A");
}

// The kept scans were made under another device id. Under this one the desktop would count them again.
void test_host_outbox_repair_with_a_failed_read_keeps_the_device_id_of_the_scans() {
  bool failed = true;
  for (long long good = 0; failed; ++good) {
    host_nvs::reset();
    OutboxStore made;
    TEST_ASSERT_TRUE(made.begin(kNamespace, "R1-OLD") && made.load());
    expectQueued(made, "A1");
    expectQueued(made, "B2");
    host_nvs::storage()["outbox/inv_outbox"]["e0"].resize(10);
    host_nvs::reboot();

    OutboxStore outbox;
    TEST_ASSERT_TRUE(outbox.begin(kNamespace, kDevice));
    TEST_ASSERT_FALSE(outbox.load());
    const auto before = host_nvs::reads();
    host_nvs::faults().losePageAtRead = good;
    std::size_t salvaged = 0;
    std::size_t dropped = 0;
    const auto result = outbox.repair(salvaged, dropped);
    failed = host_nvs::reads() - before > good;
    TEST_ASSERT_TRUE(failed || result == OutboxStore::RepairResult::Repaired);
    if (result == OutboxStore::RepairResult::Repaired) {
      TEST_ASSERT_EQUAL_STRING("R1-OLD", outbox.deviceId().c_str());
    }
  }
}

// NVS can lose the header alone (see findStoredQueue()). The scans are still there, and each has its number.
void test_host_outbox_without_a_header_finds_its_scans_across_the_wrap() {
  storeScans("ABCDEF", 125);
  stored().erase("hdr");
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 7U));
  TEST_ASSERT_EQUAL_STRING("ABCDEF", waiting(outbox).c_str());
}

void test_host_outbox_without_a_header_never_reuses_the_number_of_a_lost_scan() {
  const auto end = storeScans("ABC");
  stored().erase("hdr");
  stored().erase("e2");
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 7U));
  TEST_ASSERT_EQUAL_STRING("AB", waiting(outbox).c_str());
  TEST_ASSERT_GREATER_OR_EQUAL_UINT32(end, outbox.nextSequence());
}

void test_host_outbox_without_a_header_asks_when_a_scan_is_missing() {
  storeScans("ABCD");
  stored().erase("hdr");
  stored().erase("e1");
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 7U));
  TEST_ASSERT_TRUE(outbox.unreadable());
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(1, dropped);
  TEST_ASSERT_EQUAL_STRING("ACD", waiting(outbox).c_str());
}

// The scan in the slot is damaged, and the owner lets the scanner repair its queue. It copies the others into the other slots.
void damageAndRepair(const char* slot) {
  stored()[slot] = {0};
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_FALSE(bootWithSeed(outbox, 7U));
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  TEST_ASSERT_TRUE(outbox.repair(salvaged, dropped) == OutboxStore::RepairResult::Repaired);
  TEST_ASSERT_EQUAL_UINT32(1, dropped);
}

std::string waitingWithoutHeader() {
  stored().erase("hdr");
  host_nvs::reboot();
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 7U));
  return waiting(outbox);
}

// The power went while the repair erased the slots that it had copied.
void test_host_outbox_without_a_header_uses_the_finished_copy_of_a_repair() {
  storeScans("ABCD");
  const auto before = stored();
  damageAndRepair("e0");
  stored()["e3"] = before.at("e3");
  TEST_ASSERT_EQUAL_STRING("BCD", waitingWithoutHeader().c_str());
}

// The second repair copies back into the first slots.
void test_host_outbox_without_a_header_uses_the_whole_set_after_a_second_repair() {
  storeScans("ABCDE");
  damageAndRepair("e0");
  const auto before = stored();
  damageAndRepair("f0");
  stored()["f3"] = before.at("f3");
  TEST_ASSERT_EQUAL_STRING("CDE", waitingWithoutHeader().c_str());
}

void test_host_outbox_without_a_header_waits_for_flash_that_answers() {
  storeScans("ABCD");
  stored().erase("hdr");
  const auto before = host_nvs::storage();
  for (long long read = 0;; ++read) {
    host_nvs::storage() = before;
    host_nvs::reboot();
    host_nvs::faults().losePageAtRead = read;
    OutboxStore outbox;
    if (bootWithSeed(outbox, 7U)) TEST_ASSERT_EQUAL_UINT32(4, outbox.size());
    if (read > host_nvs::reads()) return;
  }
}

void test_host_outbox_copy_never_splits_a_utf8_sequence() {
  OutboxStore outbox;
  TEST_ASSERT_TRUE(bootWithSeed(outbox, 1U));

  // 45 ASCII bytes and U+00E9 (two bytes) fill the 47 usable bytes exactly.
  String fits;
  for (int index = 0; index < 45; ++index) fits += 'a';
  fits += "\xC3\xA9";
  DeviceEventRecord exact;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::Queued),
                        static_cast<int>(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("EXACT"), 1,
                                                        &exact, fits)));
  TEST_ASSERT_EQUAL_UINT32(47, exact.manufacturer.length());
  TEST_ASSERT_EQUAL_STRING(fits.c_str(), exact.manufacturer.c_str());

  // 46 ASCII bytes plus U+00E9 need 48 bytes: the copy stops before the whole character.
  String overflows;
  for (int index = 0; index < 46; ++index) overflows += 'a';
  overflows += "\xC3\xA9";
  DeviceEventRecord cut;
  TEST_ASSERT_EQUAL_INT(static_cast<int>(OutboxStore::EnqueueResult::Queued),
                        static_cast<int>(outbox.enqueue(DeviceEventKind::InventoryAdjust, String("CUT"), 1, &cut,
                                                        overflows)));
  TEST_ASSERT_EQUAL_UINT32(46, cut.manufacturer.length());
  TEST_ASSERT_EQUAL_UINT8('a', static_cast<uint8_t>(cut.manufacturer[45]));
}

void runHostOutboxRecoveryTests() {
  RUN_TEST(test_host_outbox_fresh_sequence_start_is_odd_nonzero_and_bounded);
  RUN_TEST(test_host_outbox_header_field_rule_rejects_out_of_range_values);
  RUN_TEST(test_host_outbox_new_outbox_starts_at_the_given_sequence);
  RUN_TEST(test_host_outbox_erased_outbox_does_not_reuse_event_ids);
  RUN_TEST(test_host_outbox_out_of_range_head_is_refused_not_clamped);
  RUN_TEST(test_host_outbox_header_without_the_magic_is_refused);
  RUN_TEST(test_host_outbox_foreign_header_with_scans_is_refused_and_kept_intact);
  RUN_TEST(test_host_outbox_empty_foreign_header_is_adopted_and_keeps_its_sequence);
  RUN_TEST(test_host_outbox_empty_foreign_header_without_a_sequence_is_refused_and_kept);
  RUN_TEST(test_host_outbox_failed_adoption_keeps_the_header_and_retries_at_next_boot);
  RUN_TEST(test_host_outbox_operator_discard_recovers_a_foreign_header);
  RUN_TEST(test_host_outbox_first_scan_after_a_discard_keeps_its_id);
  RUN_TEST(test_host_outbox_operator_discard_removes_an_unrecognised_legacy_blob);
  RUN_TEST(test_host_outbox_repair_with_a_failed_read_keeps_the_device_id_of_the_scans);
  RUN_TEST(test_host_outbox_without_a_header_finds_its_scans_across_the_wrap);
  RUN_TEST(test_host_outbox_without_a_header_never_reuses_the_number_of_a_lost_scan);
  RUN_TEST(test_host_outbox_without_a_header_asks_when_a_scan_is_missing);
  RUN_TEST(test_host_outbox_without_a_header_uses_the_finished_copy_of_a_repair);
  RUN_TEST(test_host_outbox_without_a_header_uses_the_whole_set_after_a_second_repair);
  RUN_TEST(test_host_outbox_without_a_header_waits_for_flash_that_answers);
  RUN_TEST(test_host_outbox_copy_never_splits_a_utf8_sequence);
}
