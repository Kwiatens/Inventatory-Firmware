// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <Arduino.h>
#include <Preferences.h>

#include "InventatoryScanOutbox.h"

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace inventatory_scan {

enum class DeviceEventKind : uint8_t {
  InventoryAdjust = 1,
  InventoryReceive = 2,
};

struct DeviceEventRecord {
  String eventId;
  uint32_t sequence = 0;
  DeviceEventKind kind = DeviceEventKind::InventoryAdjust;
  String code;
  String manufacturer;
  String manufacturerPartNumber;
  String encodedPartName;
  int value = 0;
};

// The queue has its own flash partition (partitions.csv). Settings and pairing stay in "nvs", so a full
// queue cannot take their space.
constexpr char kOutboxPartition[] = "outbox";

class OutboxStore {
 public:
  static constexpr std::size_t kCapacity = 128;
  // Older firmware kept the queue in "nvs", in 16 slots. load() moves it once.
  static constexpr std::size_t kOldCapacity = 16;

  enum class EnqueueResult : uint8_t {
    Queued,
    QueueFull,       // Queue holds kCapacity events; the PC must sync first.
    Rejected,        // The event itself cannot be represented (empty/oversized code, zero value).
    StorageFailed,   // NVS refused the write; the event was not persisted.
  };

  // NVS namespace limit: 15 characters plus terminator. A longer name fails nvs_open.
  static constexpr std::size_t kMaxNamespaceLength = 15;

  // freshSequenceStart applies only when there is no queue header yet. Firmware passes
  // freshOutboxSequenceStart(); the default of 1 is for tests.
  bool begin(const char* namespaceName = "inv_outbox", const char* deviceId = nullptr,
             uint32_t freshSequenceStart = 1U);
  void end();
  bool load();
  // Opens the partition again and loads the queue from it. NVS gives up a page after one failed access: until
  // then its keys look missing, or nothing can be stored.
  bool reload();

  EnqueueResult enqueue(DeviceEventKind kind, const String& code, int value, DeviceEventRecord* created = nullptr,
                        const String& manufacturer = String(),
                        const String& manufacturerPartNumber = String(),
                        const String& encodedPartName = String());
  bool peek(std::size_t offset, DeviceEventRecord& event) const;
  bool pop(DeviceEventRecord* event = nullptr);
  void clear();

  // The id that names this queue's events. After load() it can differ from the one given to begin():
  // scans queued under another id keep it, so they are never sent again under a new one.
  const String& deviceId() const { return deviceId_; }
  std::size_t size() const { return count_; }
  uint16_t desktopPending() const { return desktopPending_; }
  bool acceptPrefix(std::size_t accepted, uint16_t desktopPending);
  bool empty() const { return count_ == 0; }
  bool full() const { return count_ == kCapacity; }
  std::size_t freeStorageEntries() { return storageReady_ ? prefs_.freeEntries() : 0U; }
  uint32_t nextSequence() const { return nextSequence_; }
  // False while the stored scans are not known: size() is 0 then and says nothing.
  bool loaded() const { return loaded_; }
  bool unreadable() const { return unreadable_; }
  // Stored queue is in a layout this firmware cannot read; repair removes every stored scan.
  bool incompatible() const { return incompatible_; }

  enum class RepairResult : uint8_t { Repaired, NothingToRepair, StorageFailed };
  RepairResult repair(std::size_t& salvaged, std::size_t& dropped);

  // Erases the queue in the old place once all of it is here. Call it only when this firmware is confirmed:
  // until then a rollback can bring back the older firmware, which knows only the old place.
  void eraseOldQueue();

 private:
  static constexpr uint32_t kMagic = 0x48534f51UL;
  // Older firmware numbered queues from 1, and the desktop keeps those event ids. An empty queue
  // below this floor moves to a fresh start, so its next id is not a stored one.
  static constexpr uint32_t kLowSequenceFloor = 1000000UL;
  // After a takeover the numbers jump by at least this much. Older firmware may run again after a rollback and count
  // on from the old end, and two scans must never share an id.
  static constexpr uint32_t kTakeOverSequenceGap = 1000000UL;
  // The header version names the slot set: 5 for "e<n>" keys, 6 for "f<n>" keys, which repair()
  // writes into before it commits. Older firmware reads version 6 as unreadable, never misreads it.
  static constexpr uint16_t kVersion = 5;
  static constexpr uint16_t kVersionAltSlots = 6;
  static constexpr std::size_t kCodeLen = 65;  // 64-character MPN plus null terminator.
  static constexpr std::size_t kManufacturerLen = 48;
  static constexpr std::size_t kNameLen = 64;

  // One NVS key per event, so each write stays in one small chunk. Records are read from flash when
  // needed: 128 of them in RAM would take 32 KB.
  struct Record {
    uint32_t sequence = 0;
    int32_t value = 0;
    uint8_t kind = 0;
    uint8_t reserved[3]{};
    char code[kCodeLen]{};
    char manufacturer[kManufacturerLen]{};
    char manufacturerPartNumber[kCodeLen]{};
    char encodedPartName[kNameLen]{};
  };

  // The first 16 bytes keep the same layout in every version, so an empty queue of another version
  // can be adopted after an update. Keep these offsets in every future layout.
  struct Header {
    uint32_t magic = kMagic;
    uint16_t version = kVersion;
    uint16_t count = 0;
    uint16_t head = 0;
    uint16_t desktopPending = 0;  // Formerly reserved. No change to layout or queue ownership.
    uint32_t nextSequence = 1;
    // Only in kOutboxPartition: nextSequence of the queue last taken over from "nvs". It tells what is
    // left of that queue from scans that older firmware stored there after a rollback.
    uint32_t takenOverEnd = 0;
  };
  static constexpr std::size_t kOldHeaderBytes = 16;

  static_assert(offsetof(Header, version) == 4 && offsetof(Header, count) == 6 &&
                    offsetof(Header, head) == 8 && offsetof(Header, nextSequence) == 12 &&
                    offsetof(Header, takenOverEnd) == kOldHeaderBytes,
                "the header fields that every layout shares must keep their offsets");
  static_assert(std::is_trivially_copyable<Record>::value, "Record must be trivially copyable");
  static_assert(std::is_trivially_copyable<Header>::value, "Header must be trivially copyable");
  static_assert(sizeof(Record) <= 512U, "Record must stay inside a single NVS blob chunk");

  enum class KeyState : uint8_t { Stored, Missing, Unreadable };
  // Absent: no header key. Valid: readable here. OtherVersion: another layout, read via the shared
  // fields. Invalid: damaged or out of range. Unreadable: flash did not answer, so nothing is known.
  enum class HeaderState : uint8_t { Absent, Valid, Invalid, OtherVersion, Unreadable };
  // A queue in flash: the one in kOutboxPartition, or the one older firmware left in "nvs".
  struct StoredQueue {
    Preferences* prefs = nullptr;
    std::size_t capacity = 0;
    std::size_t headerBytes = 0;
    HeaderState state = HeaderState::Absent;
    Header header;
  };
  enum class MigrationResult : uint8_t { Migrated, NotRecognized, WriteFailed };

  static void copyString(char* dest, std::size_t capacity, const String& value);
  static void slotKey(uint8_t generation, std::size_t slot, char (&out)[8]);
  static uint8_t generationOf(uint16_t version);
  bool flashAnswers(const Preferences& prefs) const;
  KeyState lookUp(Preferences& prefs, const char* key) const;
  HeaderState readHeader(StoredQueue& stored) const;
  static bool readRecord(Preferences& prefs, uint8_t generation, std::size_t slot, Record& record);

  bool ensureStorage();
  bool reopen();
  // Call before writing.
  bool ready();
  bool holds(uint32_t sequence) const;
  // Different at every start: a queue can be taken over twice, when flash loses the header after the first time.
  uint32_t sequenceGap() const { return kTakeOverSequenceGap + freshSequenceStart_ % kTakeOverSequenceGap; }
  StoredQueue newQueue();
  StoredQueue oldQueue();
  StoredQueue findStoredQueue();
  void findQueueByItsScans(StoredQueue& stored, const Header& old);
  bool isOld(const StoredQueue& stored) const { return stored.prefs == &oldPrefs_; }
  bool loadQueue();
  bool loadStoredQueue();
  bool everyRecordReadable(const StoredQueue& stored) const;
  bool readDeviceId(Preferences& prefs, String& id) const;
  bool copyOldDeviceId();
  bool takeOverOldQueue(const StoredQueue& old);
  void takeOverNewerOldQueue();
  MigrationResult migrateLegacyState();
  bool commitNewQueue(std::size_t count, uint32_t nextSequence, uint8_t generation);
  void useQueue(const OutboxQueueState& state, uint8_t generation);
  void raiseLowSequenceOfEmptyQueue();
  bool settleDeviceId();

  DeviceEventRecord fromRecord(const Record& record) const;
  bool writeHeader(const OutboxQueueState& state, uint8_t generation);
  bool writeSlot(uint8_t generation, std::size_t slot, const Record& record);
  void eraseSlot(uint8_t generation, std::size_t slot);
  void eraseAllSlots(uint8_t generation);
  bool writeDeviceId(const String& id);
  bool written(bool reported);
  RepairResult discardUnreadableQueue(bool oldIsLost, std::size_t& dropped);

  mutable Preferences prefs_;  // peek() reads flash.
  Preferences oldPrefs_;
  String namespaceName_;
  String deviceId_;
  bool deviceIdSettled_ = false;
  bool storageReady_ = false;
  bool loaded_ = false;
  bool mustReopen_ = false;  // A write failed, see written().
  bool headerWasSeen_ = false;
  Header lastHeader_;  // What flash had at last, see findStoredQueue().
  bool unreadable_ = false;
  bool incompatible_ = false;
  // The slot set the current header uses: 0 for "e<n>", 1 for "f<n>". See kVersionAltSlots.
  uint8_t generation_ = 0;
  std::size_t count_ = 0;
  uint16_t desktopPending_ = 0;
  std::size_t head_ = 0;
  std::size_t tail_ = 0;
  uint32_t nextSequence_ = 1;
  uint32_t freshSequenceStart_ = 1;
  uint32_t takenOverEnd_ = 0;
};

}  // namespace inventatory_scan
