// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* bytes, uint32_t length);
