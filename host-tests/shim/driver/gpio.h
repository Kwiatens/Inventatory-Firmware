// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "host_board.h"

#include <cstdint>

using gpio_num_t = int;
constexpr int GPIO_MODE_INPUT = 1;
constexpr int GPIO_MODE_OUTPUT = 2;

inline void gpio_set_level(gpio_num_t pin, uint32_t level) { hostBoard().setPin(pin, static_cast<int>(level)); }
inline void gpio_set_direction(gpio_num_t, int) {}
inline void gpio_hold_en(gpio_num_t pin) { hostBoard().held[pin] = true; }
inline void gpio_hold_dis(gpio_num_t pin) { hostBoard().held[pin] = false; }
inline void gpio_pullup_en(gpio_num_t) {}
inline void gpio_pullup_dis(gpio_num_t) {}
inline void gpio_deep_sleep_hold_en() {}
inline void gpio_deep_sleep_hold_dis() {}
