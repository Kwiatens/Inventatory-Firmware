// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "storage/queue_partition.h"

#include "log/device_log.h"
#include "storage/outbox_store.h"

#include <esp_err.h>
#include <esp_flash.h>
#include <esp_partition.h>

namespace inventatory_scan {

namespace {

// The "outbox" line of partitions.csv. tools/test_ota_tools.py compares the two.
constexpr uint32_t kQueuePartitionOffset = 0x610000;
constexpr uint32_t kQueuePartitionBytes = 0x40000;

}  // namespace

bool ensureQueuePartition() {
  if (esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, kOutboxPartition) != nullptr) {
    return true;
  }
  // Fails when the flash is too small or another partition uses the area. Nothing is written here.
  const esp_err_t error =
      esp_partition_register_external(esp_flash_default_chip, kQueuePartitionOffset, kQueuePartitionBytes,
                                      kOutboxPartition, ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_NVS, nullptr);
  deviceLog.printf("Scan queue area claimed outside the partition table: %s\r\n", esp_err_to_name(error));
  return error == ESP_OK;
}

}  // namespace inventatory_scan
