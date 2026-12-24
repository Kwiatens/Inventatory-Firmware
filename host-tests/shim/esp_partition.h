// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host partition table. A scanner that was updated over Wi-Fi has no "outbox" entry, so the firmware claims
// that area itself (src/storage/queue_partition.cpp).
#pragma once

#include "esp_err.h"
#include "esp_flash.h"

#include <cstdint>

struct esp_partition_t {
  uint32_t address;
  uint32_t size;
};

constexpr int ESP_PARTITION_TYPE_DATA = 1;
constexpr int ESP_PARTITION_SUBTYPE_DATA_NVS = 2;

struct HostPartitionTable {
  bool hasOutbox = true;
  bool canClaimOutbox = true;
};
HostPartitionTable& hostPartitionTable();

const esp_partition_t* esp_partition_find_first(int type, int subtype, const char* label);
esp_err_t esp_partition_register_external(esp_flash_t* chip, uint32_t offset, uint32_t size, const char* label, int type,
                                          int subtype, const esp_partition_t** partition);
