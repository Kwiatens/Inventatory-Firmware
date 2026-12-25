// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "esp_err.h"

// Preferences::begin() opens it again, and reads all of it from flash.
esp_err_t nvs_flash_deinit_partition(const char* partition);
