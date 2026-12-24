// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "esp_partition.h"

esp_flash_t* esp_flash_default_chip = nullptr;

HostPartitionTable& hostPartitionTable() {
  static HostPartitionTable table;
  return table;
}

const esp_partition_t* esp_partition_find_first(int, int, const char*) {
  static const esp_partition_t outbox{0x610000, 0x40000};
  return hostPartitionTable().hasOutbox ? &outbox : nullptr;
}

esp_err_t esp_partition_register_external(esp_flash_t*, uint32_t, uint32_t, const char*, int, int,
                                          const esp_partition_t**) {
  return hostPartitionTable().canClaimOutbox ? ESP_OK : ESP_FAIL;
}
