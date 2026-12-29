// Inventatory Scan R1
// The USB link between the bench build and the test tools on the PC.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "bench_link.h"

#include <Arduino.h>

#include <cstdlib>
#include <cstring>

namespace bench {

namespace {

constexpr char kLineStart = 0x01;
constexpr std::size_t kChecksumBytes = 5;  // "*ABCD"
// A picture of the screen is the longest answer: 1024 bytes as hex.
constexpr std::size_t kReplyBytes = 2200;

// Cuts the text at the next space and returns what follows it.
char* cutWord(char* text) {
  char* space = std::strchr(text, ' ');
  if (space == nullptr) return text + std::strlen(text);
  *space = '\0';
  return space + 1;
}

}  // namespace

uint16_t crc16(const char* data, std::size_t length) {
  uint16_t crc = 0xFFFF;
  for (std::size_t i = 0; i < length; ++i) {
    crc ^= static_cast<uint16_t>(static_cast<uint8_t>(data[i]) << 8U);
    for (int bit = 0; bit < 8; ++bit) {
      crc = static_cast<uint16_t>((crc & 0x8000U) != 0U ? (crc << 1U) ^ 0x1021U : crc << 1U);
    }
  }
  return crc;
}

bool Link::receive(Command& command) {
  while (Serial.available() > 0) {
    const char byte = static_cast<char>(Serial.read());
    if (byte == kLineStart) {
      inLine_ = true;
      length_ = 0;
      continue;
    }
    if (!inLine_) continue;
    if (byte != '\n') {
      if (length_ + 1 >= kLineBytes) {
        inLine_ = false;
      } else {
        line_[length_++] = byte;
      }
      continue;
    }
    inLine_ = false;
    line_[length_] = '\0';
    if (length_ <= kChecksumBytes || line_[length_ - kChecksumBytes] != '*') continue;
    const std::size_t textLength = length_ - kChecksumBytes;
    if (std::strtoul(line_ + textLength + 1, nullptr, 16) != crc16(line_, textLength)) continue;
    line_[textLength] = '\0';
    command.id = line_;
    char* name = cutWord(line_);
    command.name = name;
    command.arguments = cutWord(name);
    return true;
  }
  return false;
}

void Link::reply(const char* id, bool ok, const char* text) {
  static char out[kReplyBytes];
  const int length = snprintf(out + 1, sizeof(out) - 1 - kChecksumBytes - 1, "%s %s %s", id, ok ? "ok" : "error", text);
  if (length < 0) return;
  // A longer text was cut, and the checksum covers what is left. The PC sees the missing end in the text itself.
  const std::size_t used = min(static_cast<std::size_t>(length), sizeof(out) - 1 - kChecksumBytes - 2);
  out[0] = kLineStart;
  snprintf(out + 1 + used, kChecksumBytes + 2, "*%04X\n", static_cast<unsigned>(crc16(out + 1, used)));
  // In one piece, or a log line of the other core lands in the middle of it.
  Serial.write(reinterpret_cast<const uint8_t*>(out), 1 + used + kChecksumBytes + 1);
}

}  // namespace bench
