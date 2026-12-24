// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "host_board.h"

#include "InventatoryScanGm65Frame.h"
#include "host_tasks.h"

#include <algorithm>
#include <cstdio>
#include <iterator>

using namespace inventatory_scan;

HostBoard& hostBoard() {
  static HostBoard board;
  return board;
}

void HostScannerModule::receive(const uint8_t* bytes, std::size_t length) {
  if (!connected) return;
  if (asleep) {
    // Any byte wakes the module. It restarts, so this command gets no answer.
    asleep = false;
    return;
  }
  if (length != kGm65ZoneCommandLength) return;
  const uint8_t type = bytes[2];
  const auto address = static_cast<uint16_t>((bytes[4] << 8U) | bytes[5]);
  uint8_t value = 0;
  if (type == 0x07U) value = zones[address];
  if (type == 0x08U) zones[address] = bytes[6];
  if (type == 0x08U && address == kGm65FunctionZone) asleep = bytes[6] == kGm65DeepSleep;

  uint8_t reply[kGm65ZoneReplyLength] = {0x02U, 0x00U, 0x00U, 0x01U, value, 0x33U, 0x31U};
  if (type == 0x07U) {
    const uint16_t crc = gm65Crc16(reply + 2, 3U);
    reply[5] = static_cast<uint8_t>(crc >> 8U);
    reply[6] = static_cast<uint8_t>(crc & 0xFFU);
  }
  if (portOpen) toChip.insert(toChip.end(), reply, reply + sizeof(reply));
}

void HostScannerModule::send(const std::string& bytes) {
  if (!connected || asleep || !portOpen) return;
  toChip.insert(toChip.end(), bytes.begin(), bytes.end());
}

int HostScannerModule::readByte() {
  if (toChip.empty()) return -1;
  const int value = toChip.front();
  toChip.pop_front();
  return value;
}

void HostBoard::releasePins() { std::fill(std::begin(pinLevel), std::end(pinLevel), 1); }

bool HostBoard::isClosed(const std::pair<int, int>& contact) const {
  const auto pressed = contacts.find(contact);
  return pressed != contacts.end() && host_tasks::now() < pressed->second;
}

bool HostBoard::rowIsLow(int rowPin) const {
  return std::any_of(contacts.begin(), contacts.end(), [&](const auto& entry) {
    return entry.first.second == rowPin && pinLevel[entry.first.first] == 0 && isClosed(entry.first);
  });
}

bool HostBoard::columnIsLow(int columnPin) const {
  return std::any_of(contacts.begin(), contacts.end(), [&](const auto& entry) {
    return entry.first.first == columnPin && pinLevel[entry.first.second] == 0 && isClosed(entry.first);
  });
}

void HostBoard::log(const char* text, std::size_t length) {
  if (traceLog) {
    // A line comes in pieces; the time goes before the first.
    static bool lineStart = true;
    if (lineStart) std::printf("[%lu ms] ", host_tasks::now());
    std::fwrite(text, 1, length, stdout);
    lineStart = length > 0 && text[length - 1] == '\n';
  }
  // The lock would put the two cores in order at every line and hide a data race from ThreadSanitizer.
  if (host_tasks::parallel()) return;
  const std::lock_guard<std::mutex> lock(logMutex_);
  logText_.append(text, length);
}

std::string HostBoard::logText() const {
  const std::lock_guard<std::mutex> lock(logMutex_);
  return logText_;
}

void HostBoard::clearLog() {
  const std::lock_guard<std::mutex> lock(logMutex_);
  logText_.clear();
}
