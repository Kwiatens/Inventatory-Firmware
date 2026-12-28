// Inventatory Scan R1
// The USB link between the bench build and the test tools on the PC.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace bench {

// One line from the PC: 0x01, "<id> <name> <arguments>", '*', four hex digits of CRC-16, '\n'.
// The texts point into the link's buffer and are valid until the next receive().
struct Command {
  const char* id = "";
  const char* name = "";
  const char* arguments = "";
};

class Link {
 public:
  // Never waits. False when no complete line is there yet, or when it was damaged. The PC repeats those.
  bool receive(Command& command);
  // The answer has the same form as the command, with "ok" or "error" after the id.
  void reply(const char* id, bool ok, const char* text = "");

 private:
  // A label has at most 1024 bytes, and it arrives as hex.
  static constexpr std::size_t kLineBytes = 2200;
  char line_[kLineBytes];
  std::size_t length_ = 0;
  bool inLine_ = false;
};

// CRC-16/CCITT-FALSE, the same as Python's binascii.crc_hqx(data, 0xFFFF).
uint16_t crc16(const char* data, std::size_t length);

}  // namespace bench
