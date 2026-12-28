// Inventatory Scan R1
// Wakes the scanner module and gives it its settings, step by step, so the app never waits for it.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace inventatory_scan {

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

  // The module answers and has every setting that it takes, so it can read labels.
  bool done() const { return step_ == Step::Done; }
  // Before done(): it takes too long, and next() goes on trying. After done(): some settings may be missing.
  bool failing() const { return failing_; }
  // How many settings were wrong.
  unsigned corrected() const { return corrected_; }

 private:
  enum class Step : uint8_t { Wake, Read, Write, Save, Done };
  // The module sends its settings from 0x0000 to 0x0060 in one answer.
  static constexpr std::size_t kSettingsRead = 0x61;
  static constexpr std::size_t kLongestReply = 4 + kSettingsRead + 2;

  uint32_t answerMs() const;
  void handleReply(const uint8_t* values, std::size_t count, uint32_t nowMs);
  // True when the module has taken over a setting that was wrong before.
  bool compare(const uint8_t* values);

  Step step_ = Step::Done;
  bool waiting_ = false;
  // It did not answer the first wake command.
  bool silent_ = false;
  bool failing_ = false;
  unsigned lostReads_ = 0;
  uint32_t startedAt_ = 0;
  uint32_t sentAt_ = 0;
  uint32_t answeredAt_ = 0;
  // One bit for each setting: still to send, accepted since the last wake command, wrong at some time since start(),
  // no good answer once, and no good answer twice.
  uint32_t wrong_ = 0;
  uint32_t written_ = 0;
  uint32_t wasWrong_ = 0;
  uint32_t failedOnce_ = 0;
  uint32_t refused_ = 0;
  unsigned corrected_ = 0;
  uint8_t reply_[kLongestReply]{};
  std::size_t replyLength_ = 0;
};

}  // namespace inventatory_scan
