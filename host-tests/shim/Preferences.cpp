// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "Preferences.h"

namespace host_nvs {

namespace {

Faults currentFaults;
std::atomic<long long> readCount{0};
std::atomic<long long> writeCount{0};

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

void reset() {
  storage().clear();
  reboot();
}

void reboot() {
  currentFaults = Faults{};
  readCount = 0;
  writeCount = 0;
}

bool allowRead() {
  ++readCount;
  if (isTheOne(currentFaults.failOneReadAfter)) return false;
  if (currentFaults.failReadsAfter == 0) return false;
  if (currentFaults.failReadsAfter > 0) currentFaults.failReadsAfter = currentFaults.failReadsAfter - 1;
  return true;
}

bool allowWrite() {
  if (isTheOne(currentFaults.stopChipAfterWrites)) host_tasks::stopChip(host_tasks::ChipStop::PowerCut);
  ++writeCount;
  if (currentFaults.failWrites) return false;
  if (isTheOne(currentFaults.failOneWriteAfter)) return false;
  if (currentFaults.writesBeforePowerCut == 0) return false;
  if (currentFaults.writesBeforePowerCut > 0) currentFaults.writesBeforePowerCut = currentFaults.writesBeforePowerCut - 1;
  return true;
}

std::recursive_mutex& lock() {
  static std::recursive_mutex mutex;
  return mutex;
}

}  // namespace host_nvs
