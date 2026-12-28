// Inventatory Scan R1
// The LCD in the U8g2 library, with a faster way to send a picture to it.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <U8g2lib.h>

#include <cstddef>
#include <cstdint>

namespace inventatory_scan {

class Lcd : public U8G2 {
 public:
  Lcd(uint8_t clockPin, uint8_t dataPin, uint8_t csPin, uint8_t dcPin, uint8_t resetPin);
};

// The highest bit of each byte first. The LCD takes a bit when the clock goes up.
void sendLcdBytes(const uint8_t* bytes, std::size_t count, uint8_t clockPin, uint8_t dataPin);

}  // namespace inventatory_scan
