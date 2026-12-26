// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstddef>
#include <cstdint>

#include <nvs.h>
#include <nvs_flash.h>

namespace inventatory_scan {

// Preferences answers a failed read with the default value, as if the key were missing. So a read that finds
// nothing is repeated before anything is overwritten, erased or asked for again because of it. That helps when a
// value was read badly. When NVS could not look the key up, it goes on saying "missing" until its partition is
// opened again: see flashAnswers().
template <typename Read>
bool readSucceeds(Read read) {
  constexpr uint8_t kAttempts = 3;
  for (uint8_t attempt = 0; attempt < kAttempts; ++attempt) {
    if (read()) return true;
  }
  return false;
}

// NVS says "not found" also about a key that it could not read. Only its statistics tell the difference: they fail
// while a page is given up (nvs.h, nvs_get_stats). Nothing of ours may write to "nvs" during that time, and opening a new
// namespace writes too: it could take the last free page, and the Arduino core erases the partition when a start finds
// none. The pairing and all settings are in it.
inline bool flashAnswers(const char* partition) {
  nvs_stats_t stats;
  return nvs_get_stats(partition, &stats) == ESP_OK;
}

// One failed read while NVS (ESP-IDF 4.4) opens a partition can hide its newest page, and nothing reports it. Values
// are missing then, and NVS fills other pages until none is free. At the next start it cannot open the partition, and
// the Arduino core erases "nvs" when that happens. So this opens it until it finds the same number of entries twice.
// Nobody may use the partition at that time.
inline bool openWholePartition(const char* partition) {
  std::size_t entries = SIZE_MAX;
  for (uint8_t attempt = 0; attempt < 5; ++attempt) {
    nvs_stats_t stats;
    nvs_flash_deinit_partition(partition);
    if (nvs_flash_init_partition(partition) != ESP_OK || nvs_get_stats(partition, &stats) != ESP_OK) continue;
    if (stats.used_entries == entries) return true;
    entries = stats.used_entries;
  }
  return false;
}

}  // namespace inventatory_scan
