// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "BLEDevice.h"

enum esp_bluedroid_status_t {
  ESP_BLUEDROID_STATUS_UNINITIALIZED,
  ESP_BLUEDROID_STATUS_INITIALIZED,
  ESP_BLUEDROID_STATUS_ENABLED,
};

inline esp_bluedroid_status_t esp_bluedroid_get_status() {
  return hostBluetooth().started ? ESP_BLUEDROID_STATUS_ENABLED : ESP_BLUEDROID_STATUS_UNINITIALIZED;
}
