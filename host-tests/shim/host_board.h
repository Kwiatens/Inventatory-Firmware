// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The hardware around the chip: keypad contacts, pin levels, ADC inputs and the GM65 module.
#pragma once

#include "host_scanner_module.h"

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

struct HostBoard {
  uint32_t cpuMhz = 240;
  // How much of a label fits in while the app is busy. Without setRxBufferSize() the core takes 256 bytes.
  std::size_t uartRxBytes = 256;
  static constexpr int kPins = 49;

  HostBoard() { releasePins(); }
  // A reset leaves every pin undriven, and the keypad lines have pull-ups. Held pins keep their level.
  void releasePins();
  void setPin(int pin, int level) {
    if (!held[pin]) pinLevel[pin] = level;
  }

  int pinLevel[kPins];
  // A held pin ignores the chip until it is released, also after a wake from deep sleep.
  bool held[kPins]{};
  // The pins that end deep sleep when they go low, one bit each.
  uint64_t wakePins = 0;
  uint32_t pinMillivolts[kPins]{};
  // Only a power cut ends it, a reset of the chip doesn't. A reading hangs until then.
  bool adcInReset = false;
  // Pressed keypad contacts, as column pin and row pin, and when the finger lets go. The time matters: the
  // firmware can wait for the release without returning to its loop.
  std::map<std::pair<int, int>, unsigned long long> contacts;
  HostScannerModule scanner;

  bool isClosed(const std::pair<int, int>& contact) const;
  // A row reads low while one of its closed contacts sits on a column that is driven low.
  bool rowIsLow(int rowPin) const;
  // In deep sleep the '*' row is held low instead, and the column is read.
  bool columnIsLow(int columnPin) const;

  // Prints the device log as it comes.
  bool traceLog = false;
  void log(const char* text, std::size_t length);
  std::string logText() const;
  void clearLog();

 private:
  // Both cores print.
  mutable std::mutex logMutex_;
  std::string logText_;
};

HostBoard& hostBoard();
