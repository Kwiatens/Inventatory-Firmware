// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "BLEDevice.h"
#include "esp_err.h"

struct esp_bt_controller_config_t {};
#define BT_CONTROLLER_INIT_CONFIG_DEFAULT() \
  {}

inline esp_err_t esp_bt_controller_init(esp_bt_controller_config_t*) {
  if (hostBluetooth().fails == HostBluetooth::Fails::Controller) return ESP_ERR_NO_MEM;
  hostBluetooth().controllerReady = true;
  return ESP_OK;
}
