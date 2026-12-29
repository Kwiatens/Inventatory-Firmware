// Inventatory Scan R1
// Plays the GM65 scanner module, with the delays and the quirks of the real one.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <deque>
#include <functional>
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
  // The wire that brings the commands is broken. Its labels still arrive.
  bool hears = true;
  // Asked for every command and every answer. True loses it on the wire.
  std::function<bool()> loses;
  // A clone may only know the command for a single setting.
  bool sendsAllSettings = true;
  bool confirmsSaves = true;
  // The manual says that a wake loads the saved settings. The module of the R1 keeps what it had.
  bool reloadsOnWake = false;
  // One setting that a clone doesn't have, and what it does when it gets it.
  enum class Odd { AnswersError, KeepsItsOwn, SaysNothing };
  Odd odd = Odd::AnswersError;
  int oddAddress = -1;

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
