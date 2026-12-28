// Inventatory Scan R1
// Stopwatch of the bench build: how long things take, how often they happen, and in what order.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#include "bench_meter.h"

#include <esp_timer.h>
#include <freertos/FreeRTOS.h>

namespace bench {

namespace {

constexpr std::size_t kEvents = 256;

portMUX_TYPE gLock = portMUX_INITIALIZER_UNLOCKED;
Total gTotals[static_cast<std::size_t>(Probe::Count)];
Event gEvents[kEvents];
std::size_t gFirst = 0;
std::size_t gCount = 0;
uint32_t gLost = 0;

}  // namespace

uint32_t nowUs() { return static_cast<uint32_t>(esp_timer_get_time()); }

void note(Probe probe, uint32_t startedUs, uint32_t tookUs, uint16_t detail) {
  portENTER_CRITICAL(&gLock);
  Total& total = gTotals[static_cast<std::size_t>(probe)];
  ++total.count;
  total.sumUs += tookUs;
  if (tookUs > total.longestUs) total.longestUs = tookUs;
  if (probe != Probe::Loop) {
    if (gCount == kEvents) {
      gFirst = (gFirst + 1) % kEvents;
      --gCount;
      ++gLost;
    }
    Event& event = gEvents[(gFirst + gCount) % kEvents];
    event.startedUs = startedUs;
    event.tookUs = tookUs;
    event.detail = detail;
    event.probe = probe;
    ++gCount;
  }
  portEXIT_CRITICAL(&gLock);
}

Total total(Probe probe) {
  portENTER_CRITICAL(&gLock);
  const Total copy = gTotals[static_cast<std::size_t>(probe)];
  portEXIT_CRITICAL(&gLock);
  return copy;
}

bool takeEvent(Event& event) {
  portENTER_CRITICAL(&gLock);
  const bool found = gCount > 0;
  if (found) {
    event = gEvents[gFirst];
    gFirst = (gFirst + 1) % kEvents;
    --gCount;
  }
  portEXIT_CRITICAL(&gLock);
  return found;
}

uint32_t lostEvents() {
  portENTER_CRITICAL(&gLock);
  const uint32_t lost = gLost;
  portEXIT_CRITICAL(&gLock);
  return lost;
}

void clearMeter() {
  portENTER_CRITICAL(&gLock);
  for (Total& total : gTotals) total = Total{};
  gFirst = 0;
  gCount = 0;
  gLost = 0;
  portEXIT_CRITICAL(&gLock);
}

}  // namespace bench
