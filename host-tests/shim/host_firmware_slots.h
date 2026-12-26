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
    // Empty also when the bootloader has no record of the slot.
    State state = State::Empty;
    // The build of the firmware that starts from this slot. Only the update tests have a second one.
    std::string library = "libfirmware.so";
  };
  static constexpr std::size_t kSlotBytes = 0x300000;

  // The first image comes over USB, together with a record for it (boot_app0.bin).
  Slot slots[2] = {{"", State::Valid}, {}};
  int running = 0;
  int next = 0;
  // The build that the next update brings.
  std::string offeredLibrary = "libfirmware.so";
  // An update being written, and how much of it is there.
  bool writing = false;
  std::size_t expectedBytes = 0;
  bool failBegin = false;
  bool failEnd = false;
  // The next reads of a slot's record fail.
  int failRecordReads = 0;
  // A record is changed by erasing it and writing it again. One letter for each of the next changes: with 'e' the
  // erase fails and the record stays as it is, with 'w' the write fails and it is gone, '.' is a good one.
  std::string recordChanges;
  int recordErases = 0;

  // Scanner fresh from the factory: slot 0 runs and is valid.
  HostFirmwareSlots() { slots[0].state = State::Valid; }
  int other() const { return 1 - running; }
  // What the bootloader does at every reset.
  void boot();
};

HostFirmwareSlots& hostFirmwareSlots();
void resetHostFirmwareSlots();
