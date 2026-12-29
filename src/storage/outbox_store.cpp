// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "storage/outbox_store.h"

#include "InventatoryScanCore.h"
#include "storage/nvs_retry.h"

#include <nvs.h>
#include <nvs_flash.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace inventatory_scan {

namespace {

constexpr char kHeaderKey[] = "hdr";
constexpr char kLegacyStateKey[] = "state";
constexpr char kDeviceIdKey[] = "device";

constexpr std::size_t kLegacyCodeLen = 96;
constexpr std::size_t kLegacyV4CodeLen = 65;
constexpr std::size_t kLegacyV4ManufacturerLen = 48;
constexpr std::size_t kLegacyV4NameLen = 64;

struct LegacyRecord {
  uint32_t sequence = 0;
  char code[kLegacyCodeLen]{};
  int32_t delta = 0;
};

struct LegacyState {
  uint32_t magic = 0;
  uint16_t version = 0;
  uint16_t count = 0;
  uint16_t head = 0;
  uint16_t reserved = 0;
  uint32_t nextSequence = 1;
  LegacyRecord records[OutboxStore::kOldCapacity]{};
};

// Version 4 kept the whole queue in one 4112-byte blob.
struct LegacyRecordV4 {
  uint32_t sequence = 0;
  int32_t value = 0;
  uint8_t kind = 0;
  uint8_t reserved[3]{};
  char code[kLegacyV4CodeLen]{};
  char manufacturer[kLegacyV4ManufacturerLen]{};
  char manufacturerPartNumber[kLegacyV4CodeLen]{};
  char encodedPartName[kLegacyV4NameLen]{};
};

struct LegacyStateV4 {
  uint32_t magic = 0;
  uint16_t version = 0;
  uint16_t count = 0;
  uint16_t head = 0;
  uint16_t reserved = 0;
  uint32_t nextSequence = 1;
  LegacyRecordV4 records[OutboxStore::kOldCapacity]{};
};

// Version 2 and 4 layouts keep the shared header fields at the same offsets, so their count and
// sequence can be read.
static_assert(offsetof(LegacyState, version) == 4 && offsetof(LegacyState, count) == 6 &&
                  offsetof(LegacyState, head) == 8 && offsetof(LegacyState, nextSequence) == 12,
              "the version 2 layout must keep the shared header fields at their offsets");
static_assert(offsetof(LegacyStateV4, version) == 4 && offsetof(LegacyStateV4, count) == 6 &&
                  offsetof(LegacyStateV4, head) == 8 && offsetof(LegacyStateV4, nextSequence) == 12,
              "the version 4 layout must keep the shared header fields at their offsets");

// Legacy char arrays may be full with no NUL; read at most `capacity` bytes so the copy cannot overrun.
String boundedString(const char* data, std::size_t capacity) {
  if (data == nullptr) return String();
  std::size_t length = 0;
  while (length < capacity && data[length] != '\0') ++length;
  String value;
  value.reserve(length);
  for (std::size_t index = 0; index < length; ++index) value += data[index];
  return value;
}

// True for a partition that never held a key. False also when flash does not answer.
bool neverUsed(const char* partition) {
  nvs_stats_t stats;
  // A namespace takes one entry itself.
  return nvs_get_stats(partition, &stats) == ESP_OK && stats.used_entries <= stats.namespace_count;
}

}  // namespace

bool OutboxStore::begin(const char* namespaceName, const char* deviceId, uint32_t freshSequenceStart) {
  namespaceName_ = namespaceName == nullptr ? String() : String(namespaceName);
  deviceId_ = deviceId == nullptr ? String() : String(deviceId);
  freshSequenceStart_ = freshSequenceStart == 0 ? 1U : freshSequenceStart;
  deviceIdSettled_ = false;
  storageReady_ = false;
  loaded_ = false;
  headerWasSeen_ = false;
  return ensureStorage();
}

bool OutboxStore::ensureStorage() {
  // Retry a namespace that failed to open, so one transient NVS failure does not
  // refuse scans for the rest of the session.
  if (storageReady_) return true;
  if (namespaceName_.length() == 0 || namespaceName_.length() > kMaxNamespaceLength) return false;
  // Only the partition of the queue. The other one is also used by the pairing, the settings and the Wi-Fi driver.
  if (!openWholePartition(kOutboxPartition)) return false;
  storageReady_ = readSucceeds([&] {
    // Both must open: a queue in the old place that cannot be read must not look like an empty one.
    if (prefs_.begin(namespaceName_.c_str(), false, kOutboxPartition) &&
        oldPrefs_.begin(namespaceName_.c_str(), false)) {
      return true;
    }
    prefs_.end();
    oldPrefs_.end();
    return false;
  });
  return storageReady_;
}

void OutboxStore::end() {
  prefs_.end();
  oldPrefs_.end();
  storageReady_ = false;
  loaded_ = false;
}

bool OutboxStore::reload() {
  if (!reopen()) return false;
  // A header written while NVS could not see the old one leaves a copy behind, and the copy can win at a later start.
  // Another header replaces one of the two, and the next opening removes what is left of the other. NVS does not write
  // an equal one, so this one skips a number.
  if (!writeHeader(makeOutboxQueueState(head_, count_, tail_, nextSequence_ + 1U), generation_)) return true;
  return reopen();
}

bool OutboxStore::reopen() {
  end();
  mustReopen_ = false;
  return ensureStorage() && loadQueue();
}

bool OutboxStore::ready() {
  if (loaded_ && !mustReopen_ && flashAnswers(prefs_)) return true;
  // The header that reload() writes can fail as well. A scan stored after that could be gone at the next start.
  return reload() && !mustReopen_;
}

void OutboxStore::copyString(char* dest, std::size_t capacity, const String& value) {
  if (capacity == 0) return;
  const auto trimmed = trimCopy(value);
  auto limit = std::min(capacity - 1U, static_cast<std::size_t>(trimmed.length()));
  // Do not cut a UTF-8 sequence: back up while the first uncopied byte is a continuation byte.
  while (limit > 0 && limit < trimmed.length() && (static_cast<unsigned char>(trimmed[limit]) & 0xC0U) == 0x80U) {
    --limit;
  }
  memcpy(dest, trimmed.c_str(), limit);
  dest[limit] = '\0';
}

void OutboxStore::slotKey(uint8_t generation, std::size_t slot, char (&out)[8]) {
  if (generation == 0) {
    snprintf(out, sizeof(out), "e%u", static_cast<unsigned>(slot));
  } else {
    snprintf(out, sizeof(out), "f%u", static_cast<unsigned>(slot));
  }
}

uint8_t OutboxStore::generationOf(uint16_t version) {
  return version == kVersionAltSlots ? 1U : 0U;
}

DeviceEventRecord OutboxStore::fromRecord(const Record& record) const {
  DeviceEventRecord event;
  event.sequence = record.sequence;
  event.eventId = makeRequestId(deviceId_, record.sequence);
  event.kind = static_cast<DeviceEventKind>(record.kind);
  // Fixed arrays may lack a trailing NUL, so each field is read with its own capacity.
  event.code = boundedString(record.code, sizeof(record.code));
  event.manufacturer = boundedString(record.manufacturer, sizeof(record.manufacturer));
  event.manufacturerPartNumber = boundedString(record.manufacturerPartNumber, sizeof(record.manufacturerPartNumber));
  event.encodedPartName = boundedString(record.encodedPartName, sizeof(record.encodedPartName));
  event.value = record.value;
  return event;
}

bool OutboxStore::acceptPrefix(std::size_t accepted, uint16_t desktopPending) {
  // An unreadable queue sends nothing, so an answer that takes no scan is still a good answer.
  if (!accepted && (!loaded_ || desktopPending == desktopPending_)) return true;
  if (!loaded_ || !ready() || accepted > count_) return false;
  // A single durable header transfers ownership. A power cut cannot count a
  // submitted scan both in the local queue and on the desktop.
  auto next = makeOutboxQueueState(head_, count_, tail_, nextSequence_);
  for (std::size_t n = 0; n < accepted; ++n) {
    if (!prepareOutboxPop(next, kCapacity, next)) return false;
  }
  const auto previous = desktopPending_;
  desktopPending_ = desktopPending;
  if (!writeHeader(next, generation_)) {
    desktopPending_ = previous;
    reload();
    return false;
  }
  const auto oldHead = head_;
  head_ = next.head;
  count_ = next.count;
  tail_ = next.tail;
  for (std::size_t n = 0; n < accepted; ++n) eraseSlot(generation_, (oldHead + n) % kCapacity);
  return true;
}

bool OutboxStore::writeHeader(const OutboxQueueState& state, uint8_t generation) {
  Header header;
  header.magic = kMagic;
  header.version = generation == 0 ? kVersion : kVersionAltSlots;
  header.count = static_cast<uint16_t>(state.count);
  header.head = static_cast<uint16_t>(state.head);
  header.desktopPending = desktopPending_;
  header.nextSequence = state.nextSequence;
  header.takenOverEnd = takenOverEnd_;
  if (!written(prefs_.putBytes(kHeaderKey, &header, sizeof(header)) == sizeof(header))) return false;
  lastHeader_ = header;
  headerWasSeen_ = true;
  return true;
}

// NVS writes the new value first and erases the old one after that. When one of the two fails, the old value can stay
// and be the one that the next start finds. So nothing more is written before the partition is opened again.
bool OutboxStore::written(bool reported) {
  if (reported && flashAnswers(prefs_)) return true;
  mustReopen_ = true;
  return false;
}

bool OutboxStore::writeSlot(uint8_t generation, std::size_t slot, const Record& record) {
  char key[8];
  slotKey(generation, slot, key);
  return written(prefs_.putBytes(key, &record, sizeof(Record)) == sizeof(Record));
}

bool OutboxStore::readRecord(Preferences& prefs, uint8_t generation, std::size_t slot, Record& record) {
  char key[8];
  slotKey(generation, slot, key);
  return readSucceeds([&] {
    return prefs.getBytes(key, &record, sizeof(Record)) == sizeof(Record);
  });
}

void OutboxStore::eraseSlot(uint8_t generation, std::size_t slot) {
  char key[8];
  slotKey(generation, slot, key);
  written(prefs_.remove(key));
}

void OutboxStore::eraseAllSlots(uint8_t generation) {
  char key[8];
  for (std::size_t slot = 0; slot < kCapacity; ++slot) {
    slotKey(generation, slot, key);
    // Slow, because isKey() tries every type.
    if (prefs_.isKey(key)) eraseSlot(generation, slot);
  }
}

bool OutboxStore::writeDeviceId(const String& id) {
  return written(prefs_.putString(kDeviceIdKey, id) == id.length());
}

bool OutboxStore::flashAnswers(const Preferences& prefs) const {
  return inventatory_scan::flashAnswers(&prefs == &oldPrefs_ ? NVS_DEFAULT_PART_NAME : kOutboxPartition);
}

OutboxStore::KeyState OutboxStore::lookUp(Preferences& prefs, const char* key) const {
  if (readSucceeds([&] { return prefs.isKey(key); })) return KeyState::Stored;
  return flashAnswers(prefs) ? KeyState::Missing : KeyState::Unreadable;
}

OutboxStore::HeaderState OutboxStore::readHeader(StoredQueue& stored) const {
  auto& prefs = *stored.prefs;
  auto& header = stored.header;
  const auto key = lookUp(prefs, kHeaderKey);
  if (key == KeyState::Missing) return HeaderState::Absent;
  if (key == KeyState::Unreadable) return HeaderState::Unreadable;
  const bool read = readSucceeds(
      [&] { return prefs.getBytes(kHeaderKey, &header, stored.headerBytes) == stored.headerBytes; });
  if (!read) {
    if (!flashAnswers(prefs)) return HeaderState::Unreadable;
    // NVS keeps the length of a value apart from its bytes. A failed write can take only the bytes.
    return prefs.getBytesLength(kHeaderKey) == stored.headerBytes ? HeaderState::Absent : HeaderState::Invalid;
  }
  if (header.magic != kMagic) return HeaderState::Invalid;
  // Version 5 uses "e<n>" slots, version 6 "f<n>" slots. Any other version is another layout.
  if (header.version != kVersion && header.version != kVersionAltSlots) return HeaderState::OtherVersion;
  if (!outboxHeaderFieldsValid(header.head, header.count, header.nextSequence, stored.capacity)) {
    return HeaderState::Invalid;
  }
  return HeaderState::Valid;
}

OutboxStore::StoredQueue OutboxStore::newQueue() {
  StoredQueue stored;
  stored.prefs = &prefs_;
  stored.capacity = kCapacity;
  stored.headerBytes = sizeof(Header);
  stored.state = readHeader(stored);
  return stored;
}

OutboxStore::StoredQueue OutboxStore::oldQueue() {
  StoredQueue stored;
  stored.prefs = &oldPrefs_;
  stored.capacity = kOldCapacity;
  stored.headerBytes = kOldHeaderBytes;
  stored.state = readHeader(stored);
  return stored;
}

// Every scan has its number and lies behind the one before it, so the oldest and the newest tell where the queue is.
// Scans that were sent already are known to the PC by their id.
void OutboxStore::findQueueByItsScans(StoredQueue& stored, const Header& old) {
  Record record;
  std::size_t mostScans = 0;
  uint32_t newest = 0;
  for (uint8_t generation = 0; generation < 2; ++generation) {
    std::size_t scans = 0;
    std::size_t oldestSlot = 0;
    std::size_t newestSlot = 0;
    uint32_t first = UINT32_MAX;
    uint32_t last = 0;
    for (std::size_t slot = 0; slot < kCapacity; ++slot) {
      char key[8];
      slotKey(generation, slot, key);
      if (!prefs_.isKey(key) || !readRecord(prefs_, generation, slot, record)) continue;
      // Scans on their way here from the old queue are still there.
      if (record.sequence < old.nextSequence && old.nextSequence - record.sequence <= old.count) continue;
      ++scans;
      if (record.sequence < first) {
        first = record.sequence;
        oldestSlot = slot;
      }
      if (record.sequence > last) {
        last = record.sequence;
        newestSlot = slot;
      }
    }
    // A repair copies the scans into the other set, so both can have the newest one. The copy that was not finished,
    // or is erased already in part, has fewer.
    if (scans == 0 || last < newest || (last == newest && scans <= mostScans)) continue;
    newest = last;
    mostScans = scans;
    stored.header.version = generation == 0 ? kVersion : kVersionAltSlots;
    stored.header.head = static_cast<uint16_t>(oldestSlot);
    stored.header.count = static_cast<uint16_t>((newestSlot + kCapacity - oldestSlot) % kCapacity + 1U);
    // The newest scan can be lost as well, while the PC knows it already. Its number must not come again.
    stored.header.nextSequence = newest + sequenceGap();
    stored.state = HeaderState::Valid;
  }
  if (!flashAnswers(prefs_)) stored.state = HeaderState::Unreadable;
}

// The new place wins as soon as it has a queue. Until then the old place holds it.
OutboxStore::StoredQueue OutboxStore::findStoredQueue() {
  auto stored = newQueue();
  if (stored.state == HeaderState::Valid) {
    lastHeader_ = stored.header;
    headerWasSeen_ = true;
  }
  if (stored.state != HeaderState::Absent) return stored;

  // The header can be gone while its scans stay. NVS (ESP-IDF 4.4) erases both the old and the new one after a failed
  // write (Storage::writeMultiPageBlob), and at a start after a failed read (Storage::eraseOrphanDataBlobs).
  if (headerWasSeen_) {
    stored.header = lastHeader_;
    stored.state = HeaderState::Valid;
    return stored;
  }
  const auto old = oldQueue();
  stored.header = Header();
  const bool nothingOlder = old.state == HeaderState::Absent && lookUp(oldPrefs_, kLegacyStateKey) == KeyState::Missing;
  if ((old.state == HeaderState::Valid || nothingOlder) && !neverUsed(kOutboxPartition)) {
    findQueueByItsScans(stored, old.header);
  }
  return stored.state == HeaderState::Absent ? old : stored;
}

bool OutboxStore::everyRecordReadable(const StoredQueue& stored) const {
  Record record;
  for (std::size_t offset = 0; offset < stored.header.count; ++offset) {
    const auto slot = (stored.header.head + offset) % stored.capacity;
    if (!readRecord(*stored.prefs, generationOf(stored.header.version), slot, record)) return false;
  }
  return true;
}

void OutboxStore::useQueue(const OutboxQueueState& state, uint8_t generation) {
  head_ = state.head;
  count_ = state.count;
  tail_ = state.tail;
  nextSequence_ = state.nextSequence;
  generation_ = generation;
}

// Commits records already written to slots 0 to count - 1. Until this header is stored, the queue
// they were copied from stays the valid one.
bool OutboxStore::commitNewQueue(std::size_t count, uint32_t nextSequence, uint8_t generation) {
  const auto state = makeOutboxQueueState(0, count, count % kCapacity, nextSequence);
  if (!writeHeader(state, generation)) return false;
  useQueue(state, generation);
  return true;
}

void OutboxStore::eraseOldQueue() {
  if (!loaded_) return;
  const auto old = oldQueue();
  if (old.state == HeaderState::Valid && (old.header.count == 0 || old.header.nextSequence == takenOverEnd_)) {
    oldPrefs_.clear();
  } else if (old.state == HeaderState::Absent && oldPrefs_.isKey(kLegacyStateKey)) {
    oldPrefs_.remove(kLegacyStateKey);
  }
}

// The id the scans were queued under; empty when none is stored. False when there is one that cannot be read.
bool OutboxStore::readDeviceId(Preferences& prefs, String& id) const {
  id = String();
  const auto key = lookUp(prefs, kDeviceIdKey);
  if (key != KeyState::Stored) return key == KeyState::Missing;
  return readSucceeds([&] {
    id = prefs.getString(kDeviceIdKey, "");
    return id.length() > 0;
  });
}

// The scans keep the id they were queued under. See settleDeviceId().
bool OutboxStore::copyOldDeviceId() {
  String queuedUnder;
  return readDeviceId(oldPrefs_, queuedUnder) &&
         (queuedUnder.length() == 0 || writeDeviceId(queuedUnder));
}

// Adds the scans of the old place behind the ones here. The header write is the single commit, and it also
// records which queue was taken over. The event ids stay, so the desktop knows a scan it already has.
bool OutboxStore::takeOverOldQueue(const StoredQueue& old) {
  if (old.header.count > kCapacity - count_) return false;
  Record record;
  for (std::size_t offset = 0; offset < old.header.count; ++offset) {
    const auto slot = (old.header.head + offset) % old.capacity;
    if (!readRecord(*old.prefs, generationOf(old.header.version), slot, record) ||
        !writeSlot(generation_, (tail_ + offset) % kCapacity, record)) {
      return false;
    }
  }
  const auto next = makeOutboxQueueState(head_, count_ + old.header.count, (tail_ + old.header.count) % kCapacity,
                                         nextSequence_);
  const auto previous = takenOverEnd_;
  takenOverEnd_ = old.header.nextSequence;
  if (!writeHeader(next, generation_)) {
    takenOverEnd_ = previous;
    return false;
  }
  useQueue(next, generation_);
  return true;
}

// Runs after the queue here is loaded. The old place then holds nothing, a queue already taken over, or one
// that older firmware went on with after a rollback. What cannot be taken over now stays there.
void OutboxStore::takeOverNewerOldQueue() {
  const auto old = oldQueue();
  if (old.state == HeaderState::Valid && old.header.count > 0 && old.header.nextSequence != takenOverEnd_) {
    takeOverOldQueue(old);
  }
}

// A failed header write keeps the old sequence; the next boot tries again.
void OutboxStore::raiseLowSequenceOfEmptyQueue() {
  if (count_ != 0 || nextSequence_ >= kLowSequenceFloor || freshSequenceStart_ < kLowSequenceFloor) return;
  const auto previous = nextSequence_;
  nextSequence_ = freshSequenceStart_;
  if (!writeHeader(makeOutboxQueueState(head_, count_, tail_, nextSequence_), generation_)) {
    nextSequence_ = previous;
  }
}

OutboxStore::MigrationResult OutboxStore::migrateLegacyState() {
  const auto storedLength = oldPrefs_.getBytesLength(kLegacyStateKey);
  if (storedLength != sizeof(LegacyState) && storedLength != sizeof(LegacyStateV4)) {
    return MigrationResult::NotRecognized;
  }

  // The version 4 blob is 4 KiB, so it is read from the heap, not the task stack.
  const auto buffer = static_cast<uint8_t*>(malloc(storedLength));
  if (buffer == nullptr) return MigrationResult::WriteFailed;
  const bool read = oldPrefs_.getBytes(kLegacyStateKey, buffer, storedLength) == storedLength;

  auto outcome = MigrationResult::NotRecognized;
  if (read && storedLength == sizeof(LegacyStateV4)) {
    const auto* legacy = reinterpret_cast<const LegacyStateV4*>(buffer);
    if (legacy->magic == kMagic && legacy->version == 4 &&
        outboxHeaderFieldsValid(legacy->head, legacy->count, legacy->nextSequence, kOldCapacity)) {
      bool stored = true;
      for (std::size_t offset = 0; stored && offset < legacy->count; ++offset) {
        const auto& source = legacy->records[(legacy->head + offset) % kOldCapacity];
        Record record;
        record.sequence = source.sequence;
        record.value = source.value;
        record.kind = source.kind;
        copyString(record.code, sizeof(record.code), boundedString(source.code, sizeof(source.code)));
        copyString(record.manufacturer, sizeof(record.manufacturer),
                   boundedString(source.manufacturer, sizeof(source.manufacturer)));
        copyString(record.manufacturerPartNumber, sizeof(record.manufacturerPartNumber),
                   boundedString(source.manufacturerPartNumber, sizeof(source.manufacturerPartNumber)));
        copyString(record.encodedPartName, sizeof(record.encodedPartName),
                   boundedString(source.encodedPartName, sizeof(source.encodedPartName)));
        stored = writeSlot(0, offset, record);
      }
      outcome = stored && commitNewQueue(legacy->count, legacy->nextSequence, 0) ? MigrationResult::Migrated
                                                                                : MigrationResult::WriteFailed;
    }
  } else if (read) {
    const auto* legacy = reinterpret_cast<const LegacyState*>(buffer);
    if (legacy->magic == kMagic && legacy->version == 2 &&
        outboxHeaderFieldsValid(legacy->head, legacy->count, legacy->nextSequence, kOldCapacity)) {
      bool stored = true;
      for (std::size_t offset = 0; stored && offset < legacy->count; ++offset) {
        const auto& source = legacy->records[(legacy->head + offset) % kOldCapacity];
        Record record;
        record.sequence = source.sequence;
        record.value = source.delta;
        record.kind = static_cast<uint8_t>(DeviceEventKind::InventoryAdjust);
        copyString(record.code, sizeof(record.code), boundedString(source.code, sizeof(source.code)));
        stored = writeSlot(0, offset, record);
      }
      outcome = stored && commitNewQueue(legacy->count, legacy->nextSequence, 0) ? MigrationResult::Migrated
                                                                                : MigrationResult::WriteFailed;
    }
  }

  free(buffer);
  return outcome;
}

// After a failed read, only another opening of the partition finds the queue again.
bool OutboxStore::load() { return loadQueue() || reopen(); }

bool OutboxStore::loadQueue() {
  if (!loadStoredQueue()) return false;
  String queuedUnder;
  if (count_ > 0 && !readDeviceId(prefs_, queuedUnder)) {
    // Sent under a new id, these scans would count twice if the desktop already has them.
    clear();
    loaded_ = false;
    unreadable_ = true;
    return false;
  }
  settleDeviceId();
  return true;
}

// Event ids are built from the device id, so a new id applies only once the queue is empty.
bool OutboxStore::settleDeviceId() {
  if (deviceIdSettled_ || deviceId_.length() == 0) return true;
  String stored;
  const bool readable = readDeviceId(prefs_, stored);
  if (count_ > 0 && !readable) return false;
  if (count_ > 0 && stored.length() > 0) {
    deviceId_ = stored;
    deviceIdSettled_ = true;
  } else {
    // A queue from firmware that did not store the id was made under the one it was built with.
    deviceIdSettled_ = (readable && stored == deviceId_) || writeDeviceId(deviceId_);
  }
  return deviceIdSettled_;
}

bool OutboxStore::loadStoredQueue() {
  loaded_ = false;
  unreadable_ = false;
  incompatible_ = false;
  if (!storageReady_) {
    clear();
    return false;
  }

  const auto stored = findStoredQueue();
  const auto& header = stored.header;
  if (stored.state == HeaderState::Valid) {
    if (!everyRecordReadable(stored)) {
      // A queued event lost its record; treat the whole queue as unreadable rather than syncing an
      // event with blank fields. Keep the NVS contents, so a transient read failure can be retried
      // on the next boot.
      clear();
      unreadable_ = true;
      return false;
    }
    clear();
    desktopPending_ = header.desktopPending;
    if (isOld(stored)) {
      nextSequence_ = header.nextSequence + sequenceGap();
      if (!copyOldDeviceId() || !takeOverOldQueue(stored)) {
        // The old queue is untouched and still the valid one. The next load tries again.
        clear();
        return false;
      }
    } else {
      takenOverEnd_ = header.takenOverEnd;
      useQueue(makeOutboxQueueState(header.head, header.count, (header.head + header.count) % kCapacity,
                                    header.nextSequence),
               generationOf(header.version));
      takeOverNewerOldQueue();
    }
    raiseLowSequenceOfEmptyQueue();
    loaded_ = true;
    return true;
  }

  if (stored.state == HeaderState::OtherVersion && header.count == 0 && header.nextSequence != 0) {
    // An empty queue left by an update from another layout. Nothing is lost; the sequence carries on,
    // so no id is reused.
    clear();
    if (commitNewQueue(0, header.nextSequence + (isOld(stored) ? sequenceGap() : 0U), 0)) {
      if (!isOld(stored)) takeOverNewerOldQueue();
      loaded_ = true;
      return true;
    }
  }

  if (stored.state == HeaderState::Unreadable) {
    clear();
    unreadable_ = true;
    return false;
  }

  if (stored.state != HeaderState::Absent) {
    // Refused header: scans from another layout (e.g. after an OTA rollback), damage, out-of-range
    // fields, or an empty header that could not be replaced. Leave the bytes for an operator repair.
    // Migration never runs here, so an older blob cannot overwrite a live queue.
    clear();
    unreadable_ = true;
    incompatible_ = true;
    return false;
  }

  // No header in either place: migrate an older layout. An unrecognised blob is kept and reported,
  // as it may hold the only copy of the queue.
  clear();
  const auto legacy = lookUp(oldPrefs_, kLegacyStateKey);
  if (legacy == KeyState::Unreadable) {
    unreadable_ = true;
    return false;
  }
  if (legacy == KeyState::Stored) {
    const auto migration = migrateLegacyState();
    if (migration == MigrationResult::Migrated) {
      loaded_ = true;
      return true;
    }
    clear();
    // WriteFailed: the old queue is still intact, so it is retried on the next boot.
    unreadable_ = migration == MigrationResult::NotRecognized;
    incompatible_ = unreadable_;
    return false;
  }

  // NVS drops a damaged entry without a word. A queue that lost its header that way still has its scans and its
  // device id, so only an operator may give it up.
  if (!neverUsed(kOutboxPartition)) {
    unreadable_ = true;
    incompatible_ = true;
    return false;
  }

  // Nothing stored: a new or erased outbox. The sequence starts at a random point so ids do not repeat.
  if (!commitNewQueue(0, freshSequenceStart_, 0)) return false;
  loaded_ = true;
  return true;
}

OutboxStore::EnqueueResult OutboxStore::enqueue(DeviceEventKind kind, const String& code, int value,
                                                DeviceEventRecord* created, const String& manufacturer,
                                                const String& manufacturerPartNumber,
                                                const String& encodedPartName) {
  const auto trimmed = trimCopy(code);
  if (trimmed.length() == 0 || trimmed.length() >= kCodeLen || value == 0) return EnqueueResult::Rejected;
  if (!ready()) return EnqueueResult::StorageFailed;
  if (full()) return EnqueueResult::QueueFull;
  // A scan stored under an id the next boot does not know would change its event id there.
  if (!settleDeviceId()) return EnqueueResult::StorageFailed;

  const auto current = makeOutboxQueueState(head_, count_, tail_, nextSequence_);
  OutboxQueueState next;
  if (!prepareOutboxEnqueue(current, kCapacity, next)) return EnqueueResult::StorageFailed;
  const auto slot = tail_;
  Record record{};
  record.sequence = nextSequence_;
  record.value = value;
  record.kind = static_cast<uint8_t>(kind);
  copyString(record.code, sizeof(record.code), trimmed);
  copyString(record.manufacturer, sizeof(record.manufacturer), manufacturer);
  copyString(record.manufacturerPartNumber, sizeof(record.manufacturerPartNumber), manufacturerPartNumber);
  copyString(record.encodedPartName, sizeof(record.encodedPartName), encodedPartName);
  // Store the record before the header: a power cut leaves at most an unreferenced slot.
  // If the first write fails, the old header still rules; the new slot is harmless.
  if (writeSlot(generation_, slot, record) && writeHeader(next, generation_)) {
    useQueue(next, generation_);
  } else if (!reload() || !holds(record.sequence)) {
    // NVS can report a header as failed that is in flash all the same (ESP_ERR_NVS_REMOVE_FAILED). What it finds
    // when it reads everything again is what the next start will find too.
    return EnqueueResult::StorageFailed;
  }
  if (created != nullptr) *created = fromRecord(record);
  return EnqueueResult::Queued;
}

bool OutboxStore::holds(uint32_t sequence) const {
  DeviceEventRecord event;
  for (std::size_t offset = 0; offset < count_; ++offset) {
    if (peek(offset, event) && event.sequence == sequence) return true;
  }
  return false;
}

bool OutboxStore::peek(std::size_t offset, DeviceEventRecord& event) const {
  Record record;
  if (!loaded_ || offset >= count_ ||
      !readRecord(prefs_, generation_, (head_ + offset) % kCapacity, record)) {
    return false;
  }
  event = fromRecord(record);
  return true;
}

bool OutboxStore::pop(DeviceEventRecord* event) {
  if (!loaded_ || empty()) return false;
  if (event != nullptr && !peek(0, *event)) return false;
  return acceptPrefix(1, desktopPending_);
}

void OutboxStore::clear() {
  desktopPending_ = 0;
  count_ = head_ = tail_ = 0;
  nextSequence_ = 1;
  generation_ = 0;
  takenOverEnd_ = 0;
}

OutboxStore::RepairResult OutboxStore::discardUnreadableQueue(bool oldIsLost, std::size_t& dropped) {
  dropped = 0;
  for (uint8_t generation = 0; generation < 2; ++generation) {
    for (std::size_t slot = 0; slot < kCapacity; ++slot) {
      char key[8];
      slotKey(generation, slot, key);
      if (prefs_.isKey(key) || (oldIsLost && oldPrefs_.isKey(key))) ++dropped;
    }
  }

  // Write the empty header first: a power cut leaves the old unreadable bytes (repairable again) or
  // an empty queue. Orphaned slots and any legacy blob are erased after that commit. The sequence
  // restarts at this boot's random point, so discarded ids are not reused in practice.
  if (!commitNewQueue(0, freshSequenceStart_, 0)) return RepairResult::StorageFailed;
  eraseAllSlots(0);
  eraseAllSlots(1);
  // Scans of older firmware are not part of what the operator gave up here.
  if (oldIsLost) {
    oldPrefs_.clear();
  } else {
    takeOverNewerOldQueue();
  }
  loaded_ = true;
  unreadable_ = false;
  incompatible_ = false;
  return RepairResult::Repaired;
}

OutboxStore::RepairResult OutboxStore::repair(std::size_t& salvaged, std::size_t& dropped) {
  salvaged = 0;
  dropped = 0;
  if (!unreadable_) return RepairResult::NothingToRepair;
  // The failure may have been a passing one. A scan that can be read again must not be given up.
  if (reload()) return RepairResult::NothingToRepair;
  if (!storageReady_) return RepairResult::StorageFailed;

  const auto stored = findStoredQueue();
  if (stored.state == HeaderState::Unreadable) return RepairResult::StorageFailed;
  if (stored.state != HeaderState::Valid) {
    // An unreadable header cannot locate the records, so the whole queue is discarded.
    // Runs only after the operator confirms the repair.
    return discardUnreadableQueue(isOld(stored), dropped);
  }

  takenOverEnd_ = isOld(stored) ? stored.header.nextSequence : stored.header.takenOverEnd;

  String queuedUnder;
  const bool nameIsKnown = readDeviceId(*stored.prefs, queuedUnder);
  if (!nameIsKnown && !flashAnswers(*stored.prefs)) return RepairResult::StorageFailed;

  // Readable records go into the slot set that the current header does not use. The header write is the
  // single commit; a power cut before it leaves the old queue repairable again.
  const uint8_t oldGeneration = generationOf(stored.header.version);
  const uint8_t newGeneration = isOld(stored) ? 0U : static_cast<uint8_t>(oldGeneration ^ 1U);
  if (isOld(stored) && !copyOldDeviceId()) return RepairResult::StorageFailed;
  Record record;
  for (std::size_t offset = 0; offset < stored.header.count; ++offset) {
    const auto slot = (stored.header.head + offset) % stored.capacity;
    if (!readRecord(*stored.prefs, oldGeneration, slot, record)) {
      if (!flashAnswers(*stored.prefs)) return RepairResult::StorageFailed;
      ++dropped;
    } else if (writeSlot(newGeneration, salvaged, record)) {
      ++salvaged;
    } else {
      return RepairResult::StorageFailed;
    }
  }
  const uint32_t nextSequence = stored.header.nextSequence + (isOld(stored) ? sequenceGap() : 0U);
  if (!commitNewQueue(salvaged, nextSequence, newGeneration)) return RepairResult::StorageFailed;
  if (!isOld(stored)) {
    eraseAllSlots(oldGeneration);
    takeOverNewerOldQueue();
  }
  // The operator gave up what cannot be read. That includes the id, or no scan could be stored again.
  if (!nameIsKnown) writeDeviceId(deviceId_);
  if (salvaged > 0 && queuedUnder.length() > 0) deviceId_ = queuedUnder;
  settleDeviceId();

  loaded_ = true;
  unreadable_ = false;
  incompatible_ = false;
  return RepairResult::Repaired;
}

}  // namespace inventatory_scan
