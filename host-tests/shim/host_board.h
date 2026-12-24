// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The hardware around the chip: keypad contacts, pin levels, ADC inputs and the GM65 module.
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <mutex>
#include <string>
#include <utility>

// The GM65 as the driver sees it: it answers zone commands, sleeps, wakes on any byte, and sends labels.
struct HostScannerModule {
  bool connected = true;
  bool asleep = false;
  bool portOpen = false;
  std::map<uint16_t, uint8_t> zones;
  std::deque<uint8_t> toChip;

  void receive(const uint8_t* bytes, std::size_t length);
  // A label read by the module. Lost while it sleeps, or while the chip has its port closed.
  void send(const std::string& bytes);
  int readByte();
};

struct HostBoard {
  static constexpr int kPins = 49;

  HostBoard() { releasePins(); }
  // A reset leaves every pin undriven, and the keypad lines have pull-ups.
  void releasePins();

  int pinLevel[kPins];
  uint32_t pinMillivolts[kPins]{};
  // Pressed keypad contacts, as column pin and row pin, and when the finger lets go. The time matters: the
  // firmware can wait for the release without returning to its loop.
  std::map<std::pair<int, int>, unsigned long> contacts;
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
