// Inventatory Scan R1
// Wakes the scanner module and gives it its settings, step by step, so the app never waits for it.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "gm65/gm65_setup.h"

#include "InventatoryScanGm65Frame.h"

#include <cstring>

namespace inventatory_scan {

namespace {

struct Setting {
  uint16_t address;
  uint8_t value;
};

constexpr Setting kSettings[] = {
    {kGm65LampZone, Gm65Setup::kReadingMode},  // Different after every sleep, see deepSleep(). Not worth a save.
    {0x0005, 0x05},  // Read interval 0.5 s between reads (manual default 1.0 s)
    {0x0006, 0xFF},  // Single-read window 25.5 s before the module stops trying (manual default 5 s)
    {0x000D, 0x00},  // Serial port output, no virtual keyboard
    {0x000E, 0x04},  // Decode success beep on, HID protocol features off
    {0x0013, 0x94},  // Same barcode not read again within 2.0 s of its last read
    {0x002E, 0x00},  // EAN13 off
    {0x002F, 0x00},  // EAN8 off
    {0x0030, 0x00},  // UPCA off
    {0x0031, 0x00},  // UPCE0 off
    {0x0032, 0x00},  // UPCE1 off
    {0x0033, 0x00},  // Code128 off (GM65 manual: 0 forbids, 1 allows)
    {0x0036, 0x00},  // Code39 off
    {0x0039, 0x00},  // Code93 off
    {0x003C, 0x00},  // Codabar off
    {0x003F, 0x01},  // QR on
    {0x0040, 0x00},  // Interleaved 2 of 5 off
    {0x0043, 0x00},  // Industrial 25 off
    {0x0046, 0x00},  // Matrix 2 of 5 off
    {0x0049, 0x00},  // Code11 off
    {0x004C, 0x00},  // MSI off
    {0x004F, 0x00},  // RSS-14 off
    {0x0050, 0x00},  // RSS limited off
    {0x0051, 0x00},  // RSS expanded off
    {0x0054, 0x01},  // Data Matrix on
    {0x0055, 0x00},  // PDF417 off
    {0x0060, 0x21},  // Raw serial output; bits 6-5 = 01 select CRLF, bit 0 allows the tail (GM65 manual)
};
constexpr std::size_t kSettingCount = sizeof(kSettings) / sizeof(kSettings[0]);
static_assert(kSettingCount < 32, "wrong_ has one bit for each");

// The start of the chip prints on the module's line, and that can hang the module. It then waits for about 400 bytes
// that are not zero, whatever they say.
constexpr std::size_t kFillerBytes = 100;
constexpr uint8_t kFiller = 0xFF;
constexpr uint32_t kFillerMs = 105;

// How long to wait for each answer, from the first byte of the command.
constexpr uint32_t kWakeMs = 120;
// The settings alone take 107 ms at 9600 baud, and a busy module took 340 ms.
constexpr uint32_t kReadMs = 600;
// A GM65 clone took up to 190 ms for a setting and 340 ms for the save. A late answer would count for the next one.
constexpr uint32_t kWriteMs = 500;
constexpr uint32_t kSaveMs = 1000;
constexpr uint32_t kPauseMs = 20;
constexpr uint32_t kFailingAfterMs = 5000;

constexpr uint8_t kReplyStart[] = {0x02, 0x00, 0x00};
constexpr std::size_t kReplyHeader = 4;

std::size_t firstOf(uint32_t bits) {
  std::size_t index = 0;
  while ((bits >> index & 1U) == 0) ++index;
  return index;
}

}  // namespace

void Gm65Setup::start(uint32_t nowMs) {
  *this = Gm65Setup();
  step_ = Step::Wake;
  startedAt_ = nowMs;
  answeredAt_ = nowMs - kPauseMs;
}

uint32_t Gm65Setup::answerMs() const {
  switch (step_) {
    case Step::Wake: return silent_ ? kFillerMs + kWakeMs : kWakeMs;
    case Step::Read: return kReadMs;
    case Step::Write: return kWriteMs;
    default: return kSaveMs;
  }
}

std::size_t Gm65Setup::next(uint32_t nowMs, uint8_t (&command)[kLongestCommand]) {
  if (done()) return 0;
  if (nowMs - startedAt_ >= kFailingAfterMs) failing_ = true;
  if (waiting_) {
    if (nowMs - sentAt_ < answerMs()) return 0;
    // No answer, or the module refused a setting. Both start from the beginning.
    silent_ = step_ == Step::Wake;
    step_ = Step::Wake;
  } else if (nowMs - answeredAt_ < kPauseMs) {
    return 0;
  }
  waiting_ = true;
  sentAt_ = nowMs;
  replyLength_ = 0;

  std::size_t filler = 0;
  if (step_ == Step::Wake) {
    if (silent_) filler = kFillerBytes;
    std::memset(command, kFiller, filler);
    gm65ZoneCommand(0x08, kGm65FunctionZone, kGm65Wake, command + filler);
  } else if (step_ == Step::Read) {
    gm65ZoneCommand(0x07, 0x0000, kSettingsRead, command);
  } else if (step_ == Step::Write) {
    const Setting& setting = kSettings[firstOf(wrong_)];
    gm65ZoneCommand(0x08, setting.address, setting.value, command);
  } else {
    gm65ZoneCommand(0x09, 0x0000, 0x00, command);
  }
  return filler + kGm65ZoneCommandLength;
}

// Labels can come in between, so everything that does not look like an answer is skipped.
void Gm65Setup::receive(uint8_t byte, uint32_t nowMs) {
  if (replyLength_ < sizeof(kReplyStart) && byte != kReplyStart[replyLength_]) replyLength_ = 0;
  if (replyLength_ == 0 && byte != kReplyStart[0]) {
    cutLabel_ = !gm65IsFrameTerminator(byte);
    return;
  }
  reply_[replyLength_++] = byte;
  if (replyLength_ < kReplyHeader) return;
  const std::size_t count = reply_[3];
  if (count > kSettingsRead) {
    replyLength_ = 0;
    return;
  }
  if (replyLength_ < kReplyHeader + count + 2) return;
  replyLength_ = 0;
  const uint16_t crc = gm65Crc16(reply_ + 2, count + 2);
  const uint8_t* sent = reply_ + kReplyHeader + count;
  if (sent[0] == crc >> 8U && sent[1] == (crc & 0xFFU)) handleReply(reply_ + kReplyHeader, count, nowMs);
}

void Gm65Setup::handleReply(const uint8_t* values, std::size_t count, uint32_t nowMs) {
  if (!waiting_) return;
  if (step_ == Step::Read) {
    // The module may still answer an earlier wake command.
    if (count != kSettingsRead) return;
    wrong_ = 0;
    unsigned wrongCount = 0;
    for (std::size_t index = 0; index < kSettingCount; ++index) {
      if (values[kSettings[index].address] == kSettings[index].value) continue;
      wrong_ |= 1U << index;
      ++wrongCount;
      if (kSettings[index].address != kGm65LampZone) save_ = true;
    }
    if (wrongCount > corrected_) corrected_ = wrongCount;
    step_ = wrong_ == 0 ? Step::Done : Step::Write;
  } else {
    const bool accepted = count == 1 && values[0] == 0x00;
    if (!accepted) return;
    if (step_ == Step::Wake) {
      step_ = Step::Read;
    } else if (step_ == Step::Save) {
      step_ = Step::Done;
    } else {
      wrong_ &= wrong_ - 1U;
      if (wrong_ == 0) step_ = save_ ? Step::Save : Step::Done;
    }
  }
  waiting_ = false;
  answeredAt_ = nowMs;
  if (done()) failing_ = false;
}

}  // namespace inventatory_scan
