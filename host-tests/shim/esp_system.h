// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

enum esp_reset_reason_t { ESP_RST_POWERON = 1, ESP_RST_SW = 3, ESP_RST_DEEPSLEEP = 8 };

// The random numbers of the chip, repeatable here: a fixed sequence from hostSeedRandom().
uint32_t esp_random();
void hostSeedRandom(uint32_t seed);

esp_reset_reason_t esp_reset_reason();
void hostSetResetReason(esp_reset_reason_t reason);

// RTC memory: kept through deep sleep, cleared by a power cut. The firmware image gathers these variables in
// one section, so the test bench can carry them over a reset (app/rtc_memory.cpp).
#define RTC_DATA_ATTR __attribute__((section("rtc_data")))
