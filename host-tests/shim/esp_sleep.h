// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "esp_system.h"
#include "host_board.h"
#include "host_tasks.h"

enum esp_sleep_wakeup_cause_t { ESP_SLEEP_WAKEUP_UNDEFINED = 0, ESP_SLEEP_WAKEUP_EXT1 = 3 };
constexpr int ESP_EXT1_WAKEUP_ANY_LOW = 0;

inline esp_sleep_wakeup_cause_t esp_sleep_get_wakeup_cause() {
  return esp_reset_reason() == ESP_RST_DEEPSLEEP ? ESP_SLEEP_WAKEUP_EXT1 : ESP_SLEEP_WAKEUP_UNDEFINED;
}
inline void esp_sleep_enable_ext1_wakeup(uint64_t pins, int) { hostBoard().wakePins = pins; }
[[noreturn]] inline void esp_deep_sleep_start() { host_tasks::stopChip(host_tasks::ChipStop::DeepSleep); }
