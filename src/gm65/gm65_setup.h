// Inventatory Scan R1
// Wakes the scanner module and gives it its settings, step by step, so the app never waits for it.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace inventatory_scan {

// Wakes the module, reads its settings, sends the wrong ones and reads again. Every part of that ends after some time,
// because a clone that doesn't know a command can still read labels.
class Gm65Setup {
 public:
  // The UART takes 128 bytes at once, so sending a command never waits.
  static constexpr std::size_t kLongestCommand = 120;
  // Continuous read, lamps standard, open LED on success, sound on (manual 9.7).
  static constexpr uint8_t kReadingMode = 0xD6;

  void start(uint32_t nowMs);
  // Puts the next command for the module into command. 0 when there is nothing to send now.
  std::size_t next(uint32_t nowMs, uint8_t (&command)[kLongestCommand]);
  void receive(uint8_t byte, uint32_t nowMs);

  bool done() const { return step_ == Step::Done; }
  // The module doesn't answer, or it refuses a setting that it needs for reading labels.
  bool failing() const { return failing_; }
  // It has not answered for a while. next() goes on trying.
  bool silent() const { return failing_ && !done(); }
  bool letsLabelsThrough() const { return done() || silent(); }
  // How many settings were wrong and are right now, and how many are still wrong or unknown.
  unsigned corrected() const;
  unsigned missing() const;

 private:
  enum class Step : uint8_t { Wake, Read, Write, Save, Done };
  // The module sends its settings from 0x0000 to 0x0060 in one answer.
  static constexpr std::size_t kSettingsRead = 0x61;
  static constexpr std::size_t kLongestReply = 4 + kSettingsRead + 2;

  uint32_t answerMs() const;
  void handleReply(const uint8_t* values, std::size_t count, uint32_t nowMs);
  void compare(const uint8_t* values);
  void handleSilence();
  void finish();

  Step step_ = Step::Done;
  bool waiting_ = false;
  bool answered_ = false;
  // It did not answer the last wake command.
  bool hangs_ = false;
  bool failing_ = false;
  // Once has to be enough, because every save wears out the module's flash.
  bool saved_ = false;
  // Counts from the first answer once there is one.
  uint32_t startedAt_ = 0;
  uint32_t sentAt_ = 0;
  uint32_t answeredAt_ = 0;
  unsigned reads_ = 0;
  // One bit for each setting: to send now, not known to be right, and wrong when it was read.
  uint32_t toSend_ = 0;
  uint32_t missing_ = 0;
  uint32_t wasWrong_ = 0;
  uint8_t reply_[kLongestReply]{};
  std::size_t replyLength_ = 0;
};

}  // namespace inventatory_scan
