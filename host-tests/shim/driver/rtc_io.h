// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "driver/gpio.h"

constexpr int RTC_GPIO_MODE_OUTPUT_ONLY = 1;
constexpr int RTC_GPIO_MODE_INPUT_ONLY = 0;

inline void rtc_gpio_init(gpio_num_t) {}
// Back to the matrix scan, which finds every line pulled up.
inline void rtc_gpio_deinit(gpio_num_t pin) { hostBoard().setPin(pin, 1); }
inline void rtc_gpio_hold_en(gpio_num_t pin) { gpio_hold_en(pin); }
inline void rtc_gpio_hold_dis(gpio_num_t pin) { gpio_hold_dis(pin); }
inline void rtc_gpio_set_direction(gpio_num_t, int) {}
inline void rtc_gpio_set_level(gpio_num_t pin, uint32_t level) { gpio_set_level(pin, level); }
inline void rtc_gpio_pulldown_dis(gpio_num_t) {}
inline void rtc_gpio_pullup_en(gpio_num_t) {}
inline uint32_t rtc_gpio_get_level(gpio_num_t pin) { return hostBoard().columnIsLow(pin) ? 0U : 1U; }
