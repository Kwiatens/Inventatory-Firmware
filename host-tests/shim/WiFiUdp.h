// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host UDP stand-in for the device log. A release build sends nothing, so nothing is recorded.
#pragma once

#include "Arduino.h"

class WiFiUDP {
 public:
  int beginPacket(IPAddress, uint16_t) { return 1; }
  size_t write(const uint8_t*, size_t length) { return length; }
  int endPacket() { return 1; }
};
