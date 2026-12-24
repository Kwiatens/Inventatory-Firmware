// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host stand-in for the Arduino Update library; it writes into host_firmware_slots.h.
#pragma once

#include <cstddef>
#include <cstdint>

#define U_FLASH 0

class UpdateClass {
 public:
  bool begin(std::size_t size, int command = U_FLASH);
  std::size_t write(uint8_t* bytes, std::size_t length);
  bool end();
  void abort();
  uint8_t getError() { return 0; }
};

extern UpdateClass Update;
