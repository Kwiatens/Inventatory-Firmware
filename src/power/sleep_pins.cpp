// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "power/sleep_pins.h"

#include "config/config.h"
#include "config/hardware.h"

#include <driver/gpio.h>

namespace inventatory_scan {

namespace {

struct SleepPin {
  gpio_num_t pin;
  uint32_t level;
};

// The GM65 wakes on any UART activity, so its RX line stays at the idle level. The backlight transistor stays off
// even without its gate pull-down. The LCD stays deselected and out of reset, so it keeps its power save.
constexpr SleepPin kSleepPins[] = {
    {static_cast<gpio_num_t>(GM65_TX_PIN), 1U},
    {static_cast<gpio_num_t>(hardware::kBacklightPin), hardware::kBacklightOffLevel},
    {static_cast<gpio_num_t>(hardware::kLcdCsPin), 1U},
    {static_cast<gpio_num_t>(hardware::kLcdResetPin), 1U},
    {static_cast<gpio_num_t>(hardware::kLcdDcPin), 0U},
    {static_cast<gpio_num_t>(hardware::kLcdClockPin), 0U},
    {static_cast<gpio_num_t>(hardware::kLcdDataPin), 0U},
};

}  // namespace

void holdPinsForDeepSleep() {
  for (const SleepPin& entry : kSleepPins) {
    // Level first, so the pin never drives the other level while it turns into an output.
    gpio_set_level(entry.pin, entry.level);
    gpio_set_direction(entry.pin, GPIO_MODE_OUTPUT);
    gpio_hold_en(entry.pin);
  }
  // The GM65 TX line may float while the module sleeps; a pull-up keeps the input pad from toggling.
  const auto scannerRx = static_cast<gpio_num_t>(GM65_RX_PIN);
  gpio_set_direction(scannerRx, GPIO_MODE_INPUT);
  gpio_pullup_en(scannerRx);
  gpio_hold_en(scannerRx);
  // Pins above GPIO21 have no RTC hold; this keeps their holds through deep sleep.
  gpio_deep_sleep_hold_en();
}

void releaseDeepSleepPins() {
  gpio_deep_sleep_hold_dis();
  for (const SleepPin& entry : kSleepPins) {
    // Set to the held level before the release, so the pin does not glitch (a low pulse on the scanner line wakes it).
    gpio_set_level(entry.pin, entry.level);
    gpio_set_direction(entry.pin, GPIO_MODE_OUTPUT);
    gpio_hold_dis(entry.pin);
  }
  const auto scannerRx = static_cast<gpio_num_t>(GM65_RX_PIN);
  gpio_hold_dis(scannerRx);
  gpio_pullup_dis(scannerRx);
}

}  // namespace inventatory_scan
