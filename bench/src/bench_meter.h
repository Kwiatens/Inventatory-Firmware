// Inventatory Scan R1
// Stopwatch of the bench build: how long things take, how often they happen, and in what order.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <cstddef>
#include <cstdint>

namespace bench {

// The PC knows these by their order, see PROBES in tools/bench/scanner.py.
enum class Probe : uint8_t {
  LabelArrived,
  KeyClosed,
  Loop,
  Frame,
  Request,
  Connect,
  Discovery,
  Counter,
  FlashWrite,
  Count,
};

struct Total {
  uint32_t count = 0;
  uint32_t longestUs = 0;
  uint64_t sumUs = 0;
};

struct Event {
  uint32_t startedUs = 0;
  uint32_t tookUs = 0;
  // For a frame the checksum of its text, for a request 1 when a signed answer came.
  uint16_t detail = 0;
  Probe probe = Probe::Count;
};

// Safe from both cores. A pass of the loop only counts in the totals, or it would push out everything else.
void note(Probe probe, uint32_t startedUs, uint32_t tookUs, uint16_t detail = 0);
Total total(Probe probe);
// Oldest first. False when there is none.
bool takeEvent(Event& event);
// Events that were pushed out before the PC fetched them.
uint32_t lostEvents();
void clearMeter();

uint32_t nowUs();

}  // namespace bench
