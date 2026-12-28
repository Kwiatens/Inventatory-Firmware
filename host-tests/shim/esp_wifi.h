// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Stand-in for the Wi-Fi driver. It takes a bandwidth only while the radio is on.
#pragma once

#include "WiFi.h"
#include "esp_err.h"

enum wifi_interface_t { WIFI_IF_STA = 0 };
enum wifi_bandwidth_t { WIFI_BW_HT20 = 1, WIFI_BW_HT40 = 2 };

inline esp_err_t esp_wifi_set_bandwidth(wifi_interface_t, wifi_bandwidth_t bandwidth) {
  if (WiFi.getMode() == WIFI_OFF) return ESP_FAIL;
  WiFi.setWideChannel(bandwidth == WIFI_BW_HT40);
  return ESP_OK;
}
