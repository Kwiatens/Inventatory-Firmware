// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The two update slots and the bootloader's part in an update: a new image runs once as "pending", and any
// reset before it is confirmed goes back to the previous one.
#pragma once

#include <cstddef>
#include <cstdint>
#include <string>

struct HostFirmwareSlots {
  enum class State { Empty, New, PendingVerify, Valid, Invalid };
  struct Slot {
    std::string image;
    State state = State::Empty;
  };
  static constexpr std::size_t kSlotBytes = 0x300000;

  Slot slots[2];
  int running = 0;
  int next = 0;
  // An update being written, and how much of it is there.
  bool writing = false;
  std::size_t expectedBytes = 0;
  bool failBegin = false;
  bool failEnd = false;

  // Scanner fresh from the factory: slot 0 runs and is valid.
  HostFirmwareSlots() { slots[0].state = State::Valid; }
  int other() const { return 1 - running; }
  // What the bootloader does at every reset.
  void boot();
};

HostFirmwareSlots& hostFirmwareSlots();
void resetHostFirmwareSlots();
