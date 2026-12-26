// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The error numbers of ESP-IDF 4.4 that the NVS library uses.
#pragma once

typedef int esp_err_t;

#define ESP_OK 0
#define ESP_FAIL (-1)
#define ESP_ERR_NO_MEM 0x101
#define ESP_ERR_INVALID_ARG 0x102
#define ESP_ERR_INVALID_STATE 0x103
#define ESP_ERR_NOT_FOUND 0x105
#define ESP_ERR_FLASH_OP_FAIL 0x6001

// On the chip this prints the error and restarts.
struct ChipRestart {};
#define ESP_ERROR_CHECK(call) \
  do {                        \
    if ((call) != ESP_OK) throw ChipRestart{}; \
  } while (0)
