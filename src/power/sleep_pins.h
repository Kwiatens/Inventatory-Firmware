// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

namespace inventatory_scan {

// Holds the scanner, LCD and backlight pins at fixed levels through deep sleep. Unheld pins float, and a floating
// scanner RX line can wake the GM65 out of its deep sleep, so it runs while the device is off. The keypad wake
// pins are held by the keypad.
void holdPinsForDeepSleep();

// Releases the holds. Call first at boot: a held pin ignores every write, so the UART and LCD would not work.
void releaseDeepSleepPins();

}  // namespace inventatory_scan
