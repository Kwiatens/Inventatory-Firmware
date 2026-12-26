// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "Preferences.h"

#include "nvs.h"
#include "nvs_flash.h"

#include <set>

namespace host_nvs {

namespace {

Faults currentFaults;
std::atomic<long long> readCount{0};
std::atomic<long long> writeCount{0};
std::set<std::string> openPartitions;
std::map<std::string, long long> closingsOf;
std::map<std::string, long long> writesWhileLostOf;
// Partitions with a page that the driver gave up.
std::set<std::string> lostToReads;
std::set<std::string> lostToWrites;
// Values that a partition gets when it is opened anew: namespace, then key.
std::map<std::string, Namespace> lateWrites;

// Counts one access against a fault. True on the access after `left` good ones, and only then.
bool isTheOne(Shared<long long>& left) {
  const long long before = left;
  if (before >= 0) left = before - 1;
  return before == 0;
}

}  // namespace

std::map<std::string, Namespace>& storage() {
  static std::map<std::string, Namespace> persisted;
  return persisted;
}

Faults& faults() { return currentFaults; }

void inject(const Faults& faults) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  currentFaults = faults;
}

long long reads() { return readCount; }
long long writes() { return writeCount; }

std::FILE*& writeLog() {
  static std::FILE* log = nullptr;
  return log;
}

void reset() {
  storage().clear();
  lateWrites.clear();
  writesWhileLostOf.clear();
  reboot();
}

void reboot() {
  currentFaults = Faults{};
  readCount = 0;
  writeCount = 0;
  closePartitions();
}

bool openPartition(const std::string& partition) {
  if (openPartitions.count(partition) > 0) return true;
  if (!allowRead(partition + "/")) return false;
  openPartitions.insert(partition);
  return true;
}

void closePartition(const std::string& partition) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  openPartitions.erase(partition);
  lostToReads.erase(partition);
  lostToWrites.erase(partition);
  for (auto space = lateWrites.begin(); space != lateWrites.end();) {
    if (partitionOf(space->first) != partition) {
      ++space;
      continue;
    }
    for (auto& [key, value] : space->second) storage()[space->first][key] = value;
    space = lateWrites.erase(space);
  }
}

long long closings(const std::string& partition) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  return closingsOf[partition];
}

void closePartitions() {
  closePartition("nvs");
  closePartition("outbox");
}

void asAfterRestart(const std::function<void()>& look) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  const auto flash = storage();
  const auto faults = currentFaults;
  const auto open = openPartitions;
  const auto closed = closingsOf;
  const auto readLosses = lostToReads;
  const auto writeLosses = lostToWrites;
  const auto late = lateWrites;
  const long long readsBefore = readCount;
  const long long writesBefore = writeCount;
  reboot();
  look();
  storage() = flash;
  currentFaults = faults;
  openPartitions = open;
  closingsOf = closed;
  lostToReads = readLosses;
  lostToWrites = writeLosses;
  lateWrites = late;
  readCount = readsBefore;
  writeCount = writesBefore;
}

void losePage(const std::string& partition, bool atWrite) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  (atWrite ? lostToWrites : lostToReads).insert(partition);
}

bool lostPage(const std::string& partition) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  return lostToReads.count(partition) > 0 || lostToWrites.count(partition) > 0 || currentFaults.failReadsAfter == 0;
}

long long writesWhileLost(const std::string& partition) {
  const std::lock_guard<std::recursive_mutex> guard(lock());
  return writesWhileLostOf[partition];
}

void countWriteWhileLost(const std::string& name) {
  if (lostPage(partitionOf(name))) ++writesWhileLostOf[partitionOf(name)];
}

bool allowRead(const std::string& name) {
  ++readCount;
  if (isTheOne(currentFaults.failOneReadAfter)) return false;
  if (isTheOne(currentFaults.losePageAtRead)) lostToReads.insert(partitionOf(name));
  if (lostPage(partitionOf(name))) return false;
  if (currentFaults.failReadsAfter > 0) currentFaults.failReadsAfter = currentFaults.failReadsAfter - 1;
  return true;
}

bool allowWrite(const std::string& name) {
  countWriteWhileLost(name);
  if (isTheOne(currentFaults.stopChipAfterWrites)) host_tasks::stopChip(host_tasks::ChipStop::PowerCut);
  ++writeCount;
  if (writeLog() != nullptr) std::fprintf(writeLog(), "%s\n", name.c_str());
  if (isTheOne(currentFaults.losePageAtWrite)) lostToWrites.insert(partitionOf(name));
  if (lostToWrites.count(partitionOf(name)) > 0) return false;
  if (currentFaults.failWrites) return false;
  if (isTheOne(currentFaults.failOneWriteAfter)) return false;
  if (currentFaults.writesBeforePowerCut == 0) return false;
  if (currentFaults.writesBeforePowerCut > 0) currentFaults.writesBeforePowerCut = currentFaults.writesBeforePowerCut - 1;
  return true;
}

bool store(const std::string& name, const char* key, const Blob& value) {
  if (!allowWrite(name)) return false;
  if (isTheOne(currentFaults.lateWriteAfter)) {
    lateWrites[name][key] = value;
    return false;
  }
  storage()[name][key] = value;
  // The newest value counts, also over one that is still to come.
  lateWrites[name].erase(key);
  return true;
}

std::recursive_mutex& lock() {
  static std::recursive_mutex mutex;
  return mutex;
}

}  // namespace host_nvs

esp_err_t nvs_get_stats(const char* partition, nvs_stats_t* stats) {
  const std::lock_guard<std::recursive_mutex> guard(host_nvs::lock());
  const std::string wanted = partition == nullptr ? NVS_DEFAULT_PART_NAME : partition;
  // The Arduino core opens the default partition before setup().
  if (wanted != NVS_DEFAULT_PART_NAME && host_nvs::openPartitions.count(wanted) == 0) return ESP_ERR_NVS_NOT_INITIALIZED;
  if (host_nvs::lostPage(wanted)) return ESP_ERR_INVALID_STATE;
  *stats = {};
  stats->total_entries = host_nvs::kEntryCapacity;
  for (const auto& [name, keys] : host_nvs::storage()) {
    if (host_nvs::partitionOf(name) != wanted) continue;
    // A namespace takes an entry of its own.
    ++stats->namespace_count;
    stats->used_entries += 1 + keys.size();
  }
  stats->free_entries = stats->total_entries - stats->used_entries;
  return ESP_OK;
}

esp_err_t nvs_flash_deinit_partition(const char* partition) {
  {
    const std::lock_guard<std::recursive_mutex> guard(host_nvs::lock());
    ++host_nvs::closingsOf[partition];
  }
  host_nvs::closePartition(partition);
  return ESP_OK;
}

esp_err_t nvs_flash_init_partition(const char* partition) {
  const std::lock_guard<std::recursive_mutex> guard(host_nvs::lock());
  return host_nvs::openPartition(partition) ? ESP_OK : ESP_FAIL;
}
