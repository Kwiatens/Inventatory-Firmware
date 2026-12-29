// Inventatory Scan R1
// Stands in for the registers that switch the pins, so a test can read what the firmware puts on a wire.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstdint>
#include <functional>

struct HostPinRegisters {
  // One bit for each pin.
  uint32_t levels = 0;
  // Called after every write.
  std::function<void(uint32_t levels)> written;

  struct Register {
    HostPinRegisters& pins;
    bool level;
    void operator=(uint32_t mask) {
      pins.levels = level ? pins.levels | mask : pins.levels & ~mask;
      if (pins.written) pins.written(pins.levels);
    }
  };
  Register out_w1ts{*this, true};
  Register out_w1tc{*this, false};
};

inline HostPinRegisters GPIO;
