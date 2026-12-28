// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "host_board.h"

#include "InventatoryScanGm65Frame.h"
#include "host_tasks.h"

#include <algorithm>
#include <cstdio>
#include <iterator>
#include <stdexcept>

using namespace inventatory_scan;

HostBoard& hostBoard() {
  static HostBoard board;
  return board;
}

void HostBoard::releasePins() {
  for (int pin = 0; pin < kPins; ++pin) setPin(pin, 1);
}

bool HostBoard::isClosed(const std::pair<int, int>& contact) const {
  const auto pressed = contacts.find(contact);
  return pressed != contacts.end() && host_tasks::uptime() < pressed->second;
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
  // A test that waits for a line would never end.
  if (host_tasks::parallel()) throw std::logic_error("the log is off while both cores run, see NEEDS_THE_LOG()");
  const std::lock_guard<std::mutex> lock(logMutex_);
  return logText_;
}

void HostBoard::clearLog() {
  const std::lock_guard<std::mutex> lock(logMutex_);
  logText_.clear();
}
