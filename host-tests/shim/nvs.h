// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Statistics of the NVS stand-in in Preferences.h.
#pragma once

#include "esp_err.h"

#include <cstddef>

#define NVS_DEFAULT_PART_NAME "nvs"
#define ESP_ERR_NVS_NOT_INITIALIZED 0x1101

struct nvs_stats_t {
  std::size_t used_entries;
  std::size_t free_entries;
  std::size_t total_entries;
  std::size_t namespace_count;
};

// Fails after a read or write error, until the partition is opened anew.
esp_err_t nvs_get_stats(const char* partition, nvs_stats_t* stats);
