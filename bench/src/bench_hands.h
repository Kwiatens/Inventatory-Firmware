// Inventatory Scan R1
// Scans labels, presses keys and sets the battery voltage for the bench build.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace bench {

// The bytes arrive one by one, as fast as the module sends them. False while the last label is still on its way.
bool sendLabel(const uint8_t* bytes, std::size_t length);
// Closes the contacts of these keys, all at once, for this long.
bool holdKeys(const char* keys, uint32_t ms);
// Sends raw bytes to the real scanner module, past the firmware. At a start the chip's boot loader prints on the same
// wire with 115200 baud, so the speed can be chosen.
void sendToModule(const uint8_t* bytes, std::size_t length, uint32_t baud);
// What the module sent since the last call, up to the limit. After a failed start the firmware does not listen, so this
// also takes what is still waiting in the port.
std::size_t heardFromModule(uint8_t* bytes, std::size_t limit);
// A module with power keeps its line high, also against a pull-down.
bool moduleHasPower();
// What the ADC reads on this pin from now on, in millivolts. A negative value gives the pin back.
bool setMillivolts(int pin, int millivolts);

}  // namespace bench
