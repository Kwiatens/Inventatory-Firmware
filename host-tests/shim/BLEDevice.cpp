// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "BLEDevice.h"

#include <memory>

namespace {
std::unique_ptr<HostBluetooth> bluetooth;
}

HostBluetooth& hostBluetooth() {
  if (!bluetooth) resetHostBluetooth();
  return *bluetooth;
}

void resetHostBluetooth() { bluetooth = std::make_unique<HostBluetooth>(); }

bool HostBluetooth::connect() {
  if (!started || !server.advertising) return false;
  esp_ble_gatts_cb_param_t parameter{};
  server.advertising = false;
  server.connected = true;
  server.callbacks().onConnect(&server, &parameter);
  return true;
}

bool HostBluetooth::pair(uint32_t typedCode) {
  if (!connect()) return false;
  const bool success = typedCode == passkey;
  security->onAuthenticationComplete({success, static_cast<uint8_t>(success ? 0 : 0x51)});
  if (!success) server.disconnect(0);
  return success;
}

void BLEServer::disconnect(uint16_t) {
  esp_ble_gatts_cb_param_t parameter{};
  connected = false;
  callbacks_->onDisconnect(this);
  callbacks_->onDisconnect(this, &parameter);
}

void BLESecurity::setStaticPIN(uint32_t pin) { hostBluetooth().passkey = pin; }

esp_err_t esp_ble_gap_set_security_param(esp_ble_sm_param_t parameter, void* value, uint8_t) {
  if (parameter == ESP_BLE_SM_SET_STATIC_PASSKEY) hostBluetooth().passkey = *static_cast<uint32_t*>(value);
  return ESP_OK;
}
