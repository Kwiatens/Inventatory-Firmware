// Inventatory Scan R1
// Plays the GM65 scanner module, with the delays and the quirks of the real one.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "host_scanner_module.h"

#include "InventatoryScanGm65Frame.h"
#include "host_tasks.h"

#include <mutex>

using namespace inventatory_scan;

namespace {

// Measured on the scanner module of an R1.
constexpr unsigned long kAnswerMs = 25;
constexpr unsigned long kSettingsAnswerMs = 180;
constexpr unsigned long kSaveMs = 340;
constexpr unsigned long kSilentAfterBootTextMs = 800;
// Not measured. It has to start first, like after the boot text.
constexpr unsigned long kSilentAfterPowerLossMs = 800;
constexpr int kHangBytes = 400;

// Writing it switches all barcode types at once, and it always reads as 04.
constexpr uint16_t kAllTypes = 0x002C;
constexpr uint16_t kBarcodeTypes[] = {0x2E, 0x2F, 0x30, 0x31, 0x32, 0x33, 0x36, 0x39, 0x3C, 0x3F,
                                      0x40, 0x43, 0x46, 0x49, 0x4C, 0x4F, 0x50, 0x51, 0x54, 0x55};

// A test can send a label from its own task while the firmware reads the port.
std::recursive_mutex mutex;
using Guard = std::lock_guard<std::recursive_mutex>;

}  // namespace

bool HostScannerModule::working() const { return connected && !asleep && host_tasks::uptime() >= workingFrom_; }

void HostScannerModule::receive(const uint8_t* bytes, std::size_t length) {
  const Guard guard(mutex);
  if (!connected || !hears) return;
  for (std::size_t index = 0; index < length; ++index) {
    const uint8_t byte = bytes[index];
    if (asleep && wakesInMs > 0) workingFrom_ = host_tasks::uptime() + wakesInMs;
    if (asleep && reloadsOnWake) settings = saved;
    asleep = false;
    if (!working()) continue;
    if (ignoredBytes_ > 0) {
      if (byte != 0) --ignoredBytes_;
      continue;
    }
    command_.push_back(byte);
    if (command_[0] != 0x7E || (command_.size() == 2 && byte != 0x00)) command_.clear();
    if (command_.size() < kGm65ZoneCommandLength) continue;
    if (!loses || !loses()) execute(command_);
    command_.clear();
  }
}

void HostScannerModule::execute(const std::vector<uint8_t>& command) {
  const uint8_t type = command[2];
  const auto address = static_cast<uint16_t>(command[4] << 8U | command[5]);
  const uint8_t value = command[6];
  if (type == 0x07U) {
    if (value > 1 && !sendsAllSettings) return;
    std::vector<uint8_t> values;
    for (uint16_t offset = 0; offset < value; ++offset) {
      const auto at = static_cast<uint16_t>(address + offset);
      values.push_back(at == kAllTypes ? 0x04 : settings[at]);
    }
    answer(values, value > 1 ? kSettingsAnswerMs : kAnswerMs);
    return;
  }
  if (type == 0x09U) {
    saved = settings;
    ++saves;
    if (confirmsSaves) answer({0x00}, kSaveMs);
    return;
  }
  if (address == oddAddress) {
    if (odd != Odd::SaysNothing) answer({static_cast<uint8_t>(odd == Odd::AnswersError ? 0x01 : 0x00)}, kAnswerMs);
    return;
  }
  if (address == kGm65FunctionZone) {
    asleep = value == kGm65DeepSleep;
  } else if (address == kAllTypes) {
    for (const uint16_t barcode : kBarcodeTypes) settings[barcode] = value == 0x02 ? 0x01 : 0x00;
  } else {
    settings[address] = value;
  }
  answer({0x00}, kAnswerMs);
}

void HostScannerModule::answer(const std::vector<uint8_t>& values, unsigned long afterMs) {
  std::vector<uint8_t> reply = {0x02, 0x00, 0x00, static_cast<uint8_t>(values.size())};
  reply.insert(reply.end(), values.begin(), values.end());
  const uint16_t crc = gm65Crc16(reply.data() + 2, reply.size() - 2);
  reply.push_back(static_cast<uint8_t>(crc >> 8U));
  reply.push_back(static_cast<uint8_t>(crc & 0xFFU));
  if (!portOpen || (loses && loses())) return;
  for (const uint8_t byte : reply) toChip_.emplace_back(host_tasks::uptime() + afterMs, byte);
}

// Zones as in the manual: 0x0000 bits 1-0 = 10 reads all the time, 0x003F and 0x0054 allow QR and Data Matrix,
// 0x0013 is the pause for the same label in 0.1 s, 0x0060 the tail.
void HostScannerModule::see(const std::string& text, Label kind, unsigned long long nowMs) {
  const Guard guard(mutex);
  const bool allowed = settings[kind == Label::Qr ? 0x003F : 0x0054] == 0x01U;
  if (!working() || (settings[0x0000] & 0x03U) != 0x02U || !allowed) return;
  const unsigned long long pauseMs = (settings[0x0013] & 0x80U) != 0U ? (settings[0x0013] & 0x7FU) * 100ULL : 0ULL;
  if (text == lastText_ && nowMs - lastReadAt_ < pauseMs) return;
  lastText_ = text;
  lastReadAt_ = nowMs;
  send(text + (settings[0x0060] == 0x21U ? "\r\n" : ""));
}

void HostScannerModule::send(const std::string& bytes) {
  const Guard guard(mutex);
  if (!working() || !portOpen) return;
  for (const char byte : bytes) toChip_.emplace_back(host_tasks::uptime(), static_cast<uint8_t>(byte));
}

int HostScannerModule::available() const {
  const Guard guard(mutex);
  int count = 0;
  for (const auto& [arrives, byte] : toChip_) {
    if (arrives > host_tasks::uptime()) break;
    ++count;
  }
  return count;
}

int HostScannerModule::readByte() {
  const Guard guard(mutex);
  if (available() == 0) return -1;
  const int value = toChip_.front().second;
  toChip_.pop_front();
  return value;
}

void HostScannerModule::openPort() {
  const Guard guard(mutex);
  portOpen = true;
}

void HostScannerModule::closePort() {
  const Guard guard(mutex);
  portOpen = false;
  toChip_.clear();
}

void HostScannerModule::chipStarted(bool printedOnItsLine) {
  const Guard guard(mutex);
  closePort();
  command_.clear();
  workingFrom_ = 0;
  if (!printedOnItsLine) return;
  asleep = false;
  workingFrom_ = kSilentAfterBootTextMs;
  if (hangsOnBootText) ignoredBytes_ = kHangBytes;
}

void HostScannerModule::losePower() {
  const Guard guard(mutex);
  settings = saved;
  asleep = false;
  workingFrom_ = host_tasks::uptime() + kSilentAfterPowerLossMs;
  command_.clear();
  ignoredBytes_ = 0;
  lastText_.clear();
}
