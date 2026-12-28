// Inventatory Scan R1
// Plays the GM65 scanner module, with the delays and the quirks of the real one.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <map>
#include <string>
#include <utility>
#include <vector>

struct HostScannerModule {
  using Settings = std::map<uint16_t, uint8_t>;

  bool connected = true;
  bool asleep = false;
  bool portOpen = false;
  // A new module has everything at 0. What is not saved is gone after a power cut.
  Settings settings;
  Settings saved;
  int saves = 0;
  // The boot text of the chip can leave the module waiting for 400 bytes that are not zero.
  bool hangsOnBootText = false;
  // It takes this long to wake up, and misses what comes in the meantime.
  unsigned long wakesInMs = 0;
  // A clone may only know the command for a single setting.
  bool sendsAllSettings = true;
  bool confirmsSaves = true;
  // Settings of a clone. It answers the first one with an error, and the second one never changes.
  int refuses = -1;
  int keepsItsOwn = -1;

  void receive(const uint8_t* bytes, std::size_t length);
  // A label in front of the module at this moment. Its settings decide whether it reads it, how the bytes end, and
  // how soon it reads the same label again.
  enum class Label { Qr, DataMatrix };
  void see(const std::string& text, Label kind, unsigned long long nowMs);
  // Bytes on the wire. Lost while it sleeps, or while the chip has its port closed.
  void send(const std::string& bytes);
  int available() const;
  int readByte();
  void openPort();
  void closePort();

  void chipStarted(bool printedOnItsLine);
  void losePower();

 private:
  void execute(const std::vector<uint8_t>& command);
  void answer(const std::vector<uint8_t>& values, unsigned long afterMs);
  bool working() const;

  // Each byte with the moment it arrives.
  std::deque<std::pair<unsigned long long, uint8_t>> toChip_;
  std::vector<uint8_t> command_;
  unsigned long long workingFrom_ = 0;
  int ignoredBytes_ = 0;
  std::string lastText_;
  unsigned long long lastReadAt_ = 0;
};
