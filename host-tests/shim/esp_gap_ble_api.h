// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The Bluetooth types and constants the pairing names. Values do not matter here.
#pragma once

#include "esp_err.h"

#include <cstdint>

using esp_bd_addr_t = uint8_t[6];
struct esp_ble_bond_dev_t {
  esp_bd_addr_t bd_addr;
};
struct esp_ble_auth_cmpl_t {
  bool success;
  uint8_t fail_reason;
};

enum esp_gatt_perm_t { ESP_GATT_PERM_READ_ENC_MITM = 1, ESP_GATT_PERM_WRITE_ENC_MITM = 2 };
enum esp_ble_sm_param_t { ESP_BLE_SM_SET_STATIC_PASSKEY, ESP_BLE_SM_ONLY_ACCEPT_SPECIFIED_SEC_AUTH };
constexpr uint8_t ESP_BLE_ONLY_ACCEPT_SPECIFIED_AUTH_ENABLE = 1;
constexpr int ESP_BLE_SEC_ENCRYPT_MITM = 3;
constexpr int ESP_IO_CAP_OUT = 0;
constexpr int ESP_LE_AUTH_REQ_SC_MITM = 12;
constexpr int ESP_BLE_ENC_KEY_MASK = 1;
constexpr int ESP_BLE_ID_KEY_MASK = 2;

inline int esp_ble_get_bond_device_num() { return 0; }
inline esp_err_t esp_ble_get_bond_device_list(int*, esp_ble_bond_dev_t*) { return ESP_OK; }
inline esp_err_t esp_ble_remove_bond_device(esp_bd_addr_t) { return ESP_OK; }
esp_err_t esp_ble_gap_set_security_param(esp_ble_sm_param_t parameter, void* value, uint8_t length);
