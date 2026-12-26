// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host stand-in for the ESP32 Preferences (NVS) API. Namespaces persist in process memory,
// so a new object sees earlier writes, as a reset device sees flash. Tests inject read and write
// failures and power cuts with host_nvs::faults(), then call host_nvs::reboot().
#pragma once

#include "Arduino.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <map>
#include <mutex>
#include <string>
#include <vector>

namespace host_nvs {

// NVS namespace and key names are limited to 15 characters plus the terminator.
constexpr std::size_t kMaxNameLength = 15;

// Approximate entry capacity; only bounds freeEntries().
constexpr std::size_t kEntryCapacity = 1000;

using Blob = std::vector<std::uint8_t>;
using Namespace = std::map<std::string, Blob>;

// A value that a test may change while both cores run.
template <typename T>
class Shared {
 public:
  Shared(T value) : value_(value) {}
  Shared(const Shared& other) : value_(other.value_.load()) {}
  Shared& operator=(const Shared& other) {
    value_ = other.value_.load();
    return *this;
  }
  operator T() const { return value_; }

 private:
  std::atomic<T> value_;
};

struct Faults {
  // Writes allowed before power cut (negative: never). Once spent, later writes and removes fail.
  Shared<long long> writesBeforePowerCut = -1;
  // The power goes away for real at the write after this many good ones: the chip stops there (negative: never).
  Shared<long long> stopChipAfterWrites = -1;
  // Fails every write and remove, like a full or broken partition.
  Shared<bool> failWrites = false;
  // Fails one write after this many good ones; the later writes work again (negative: never).
  Shared<long long> failOneWriteAfter = -1;
  // Fails one read or key lookup after this many good ones; the later reads work again (negative: never).
  Shared<long long> failOneReadAfter = -1;
  // Fails every read and key lookup after this many good ones (negative: never).
  Shared<long long> failReadsAfter = -1;
  // Fails the next key lookups. Preferences cannot tell such an error from a missing key.
  Shared<int> failLookups = 0;
  // What the real NVS does when flash fails: it gives up the page until the partition is opened anew. After this
  // many good reads one fails, and from then on nothing in its partition is found. A write still succeeds, on
  // another page (negative: never).
  Shared<long long> losePageAtRead = -1;
  // After this many good writes one fails, and from then on its partition finds nothing and stores nothing.
  Shared<long long> losePageAtWrite = -1;
  // The write after this many good ones is reported as failed, but it is there once the partition is opened anew,
  // as ESP_ERR_NVS_REMOVE_FAILED says (negative: never).
  Shared<long long> lateWriteAfter = -1;
  // Fails to open the default partition, or the one of the scan queue.
  Shared<bool> failDefaultPartition = false;
  Shared<bool> failNamedPartitions = false;
};

std::map<std::string, Namespace>& storage();
Faults& faults();
// Sets several faults in one step while both cores run.
void inject(const Faults& faults);
// Reads and writes since the last reset() or reboot(), so a test can fail each of them in turn.
long long reads();
long long writes();
// The namespace of every write goes here when set, one per line.
std::FILE*& writeLog();

// Wipes storage and faults, as a freshly flashed device would start.
void reset();
// Clears the injected faults and keeps storage: the device rebooted.
void reboot();
// The driver reads all of a partition when it is first opened. False when that fails.
bool openPartition(const std::string& partition);
// Forgets what the driver knows about a partition, so that the next access opens it anew. The faults go on.
void closePartition(const std::string& partition);
void closePartitions();
// How often the firmware itself closed the partition. A store that was open then is of no use any more.
long long closings(const std::string& partition);
// Looks at flash as the next start would find it, then puts everything back as it was.
void asAfterRestart(const std::function<void()>& look);
// The same loss as Faults::losePageAtRead and losePageAtWrite, at once and in this partition.
void losePage(const std::string& partition, bool atWrite);
// True after an access to this partition failed, until it is opened anew.
bool lostPage(const std::string& partition);
// How often a store tried to write to a partition in that time, since the last reset().
long long writesWhileLost(const std::string& partition);
void countWriteWhileLost(const std::string& name);

// "inv_outbox" lies in the partition "nvs", "outbox/inv_outbox" in "outbox".
inline std::string partitionOf(const std::string& name) {
  const auto slash = name.find('/');
  return slash == std::string::npos ? "nvs" : name.substr(0, slash);
}

// Each consumes one access. False when it must fail.
bool allowRead(const std::string& name);
bool allowWrite(const std::string& name);
// Stores a value now, or later when the fault says so. False when NVS would report an error.
bool store(const std::string& name, const char* key, const Blob& value);

// Both cores use NVS, and the real one has a lock of its own.
std::recursive_mutex& lock();

inline bool validName(const char* name) {
  return name != nullptr && name[0] != '\0' && std::strlen(name) <= kMaxNameLength;
}

}  // namespace host_nvs

class Preferences {
 public:
  // Each partition keeps its own namespaces, as on the device. No label means the default "nvs".
  bool begin(const char* name, bool readOnly = false, const char* partition = nullptr) {
    const Guard guard(host_nvs::lock());
    // As on the device, a store that is already open is not opened again.
    if (open_ || !host_nvs::validName(name)) return false;
    if (partition == nullptr && host_nvs::faults().failDefaultPartition) return false;
    if (partition != nullptr && host_nvs::faults().failNamedPartitions) return false;
    if (partition != nullptr && !host_nvs::openPartition(partition)) return false;
    const auto stored = partition == nullptr ? std::string(name) : std::string(partition) + "/" + name;
    if (readOnly && host_nvs::storage().count(stored) == 0) return false;
    // The real one writes the name of a new store.
    if (host_nvs::storage().count(stored) == 0) host_nvs::countWriteWhileLost(stored);
    name_ = stored;
    closings_ = host_nvs::closings(host_nvs::partitionOf(stored));
    readOnly_ = readOnly;
    open_ = true;
    return true;
  }

  void end() {
    open_ = false;
    name_.clear();
  }

  bool clear() {
    const Guard guard(host_nvs::lock());
    if (!writable() || !host_nvs::allowWrite(name_)) return false;
    host_nvs::storage()[name_].clear();
    return true;
  }

  bool remove(const char* key) {
    const Guard guard(host_nvs::lock());
    if (!writable() || !validKey(key) || !host_nvs::allowWrite(name_)) return false;
    return host_nvs::storage()[name_].erase(key) > 0;
  }

  bool isKey(const char* key) {
    const Guard guard(host_nvs::lock());
    if (host_nvs::faults().failLookups > 0) {
      host_nvs::faults().failLookups = host_nvs::faults().failLookups - 1;
      return false;
    }
    return read(key) != nullptr;
  }

  std::size_t freeEntries() {
    const Guard guard(host_nvs::lock());
    std::size_t used = 0;
    const auto space = host_nvs::storage().find(name_);
    if (space != host_nvs::storage().end()) used = space->second.size();
    return used >= host_nvs::kEntryCapacity ? 0 : host_nvs::kEntryCapacity - used;
  }

  std::size_t getBytesLength(const char* key) {
    const Guard guard(host_nvs::lock());
    const auto* blob = read(key);
    return blob != nullptr ? blob->size() : 0;
  }

  // Returns the number of bytes written, or 0 when the write failed.
  std::size_t putBytes(const char* key, const void* value, std::size_t length) {
    const Guard guard(host_nvs::lock());
    if (!writable() || !validKey(key) || value == nullptr) return 0;
    const auto* bytes = static_cast<const std::uint8_t*>(value);
    return host_nvs::store(name_, key, host_nvs::Blob(bytes, bytes + length)) ? length : 0;
  }

  // Returns bytes read, or 0 if the key is missing or larger than maxLength.
  std::size_t getBytes(const char* key, void* buffer, std::size_t maxLength) {
    const Guard guard(host_nvs::lock());
    const auto* blob = read(key);
    if (blob == nullptr || blob->size() > maxLength || buffer == nullptr) return 0;
    if (!blob->empty()) std::memcpy(buffer, blob->data(), blob->size());
    return blob->size();
  }

  // Puts return bytes written (0 on failure); gets return the default if missing or wrong size.
  bool getBool(const char* key, bool defaultValue = false) {
    std::uint8_t value = 0;
    return readFixed(key, value) ? value == 1 : defaultValue;
  }
  std::size_t putBool(const char* key, bool value) {
    const std::uint8_t byte = value ? 1 : 0;
    return putBytes(key, &byte, sizeof(byte));
  }
  std::uint8_t getUChar(const char* key, std::uint8_t defaultValue = 0) {
    std::uint8_t value = 0;
    return readFixed(key, value) ? value : defaultValue;
  }
  std::size_t putUChar(const char* key, std::uint8_t value) { return putBytes(key, &value, sizeof(value)); }
  std::uint16_t getUShort(const char* key, std::uint16_t defaultValue = 0) {
    std::uint16_t value = 0;
    return readFixed(key, value) ? value : defaultValue;
  }
  std::size_t putUShort(const char* key, std::uint16_t value) { return putBytes(key, &value, sizeof(value)); }
  std::uint32_t getUInt(const char* key, std::uint32_t defaultValue = 0) {
    std::uint32_t value = 0;
    return readFixed(key, value) ? value : defaultValue;
  }
  std::size_t putUInt(const char* key, std::uint32_t value) { return putBytes(key, &value, sizeof(value)); }
  std::int32_t getInt(const char* key, std::int32_t defaultValue = 0) {
    std::int32_t value = 0;
    return readFixed(key, value) ? value : defaultValue;
  }
  std::size_t putInt(const char* key, std::int32_t value) { return putBytes(key, &value, sizeof(value)); }
  std::uint64_t getULong64(const char* key, std::uint64_t defaultValue = 0) {
    std::uint64_t value = 0;
    return readFixed(key, value) ? value : defaultValue;
  }
  std::size_t putULong64(const char* key, std::uint64_t value) { return putBytes(key, &value, sizeof(value)); }
  // Returns the number of characters stored, as the ESP32 library does, or 0 on failure.
  std::size_t putString(const char* key, const String& value) {
    const std::size_t length = value.length();
    return putBytes(key, value.c_str(), length + 1U) == length + 1U ? length : 0;
  }
  String getString(const char* key, const String& defaultValue = String()) {
    const Guard guard(host_nvs::lock());
    const auto* blob = read(key);
    if (blob == nullptr || blob->empty() || blob->back() != '\0') return defaultValue;
    return String(reinterpret_cast<const char*>(blob->data()));
  }

 private:
  using Guard = std::lock_guard<std::recursive_mutex>;

  template <typename T>
  bool readFixed(const char* key, T& value) {
    const Guard guard(host_nvs::lock());
    const auto* blob = read(key);
    if (blob == nullptr || blob->size() != sizeof(T)) return false;
    std::memcpy(&value, blob->data(), sizeof(T));
    return true;
  }

  static bool validKey(const char* key) {
    return key != nullptr && key[0] != '\0' && std::strlen(key) <= host_nvs::kMaxNameLength;
  }

  bool usable() const { return open_ && closings_ == host_nvs::closings(host_nvs::partitionOf(name_)); }
  bool writable() const { return usable() && !readOnly_; }

  const host_nvs::Blob* read(const char* key) const {
    return usable() && validKey(key) && host_nvs::allowRead(name_) ? find(key) : nullptr;
  }

  const host_nvs::Blob* find(const char* key) const {
    const auto space = host_nvs::storage().find(name_);
    if (space == host_nvs::storage().end()) return nullptr;
    const auto entry = space->second.find(key);
    return entry == space->second.end() ? nullptr : &entry->second;
  }

  std::string name_;
  long long closings_ = 0;
  bool open_ = false;
  bool readOnly_ = false;
};
