// Inventatory Scan R1
// The GM65 scanner module: starts it, reads its labels and puts it to sleep.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include "InventatoryScanGm65Frame.h"
#include "gm65/gm65_setup.h"

#include <Arduino.h>
#include <cstddef>

namespace inventatory_scan {

class Gm65Scanner {
 public:
  // Opens the port and starts to wake the module. service() does the rest.
  void wake();
  // Call it on every pass of the loop until the module is ready, which takes a moment.
  void service();
  bool poll(String& code);
  // Ignores every label that has come so far.
  void flushInput();
  // Lamps off, module in deep sleep, port closed. Call it before the chip sleeps and before a standby.
  void deepSleep();
  // The module should be reading labels by now, but it doesn't answer or refuses its settings.
  bool failing() const;

 private:
  bool sendAndConfirm(uint8_t address, uint8_t value);
  void drainRx();
  void closePort();

  HardwareSerial serial_{1};
  Gm65Setup setup_;
  Gm65FrameAssembler frames_;
  bool open_ = false;
  // For the log.
  uint32_t wokenAt_ = 0;
  // The last byte that went to the setup and not to the label reader.
  uint8_t lastSetupByte_ = 0;
  uint32_t lastSetupByteAt_ = 0;
};

}  // namespace inventatory_scan
