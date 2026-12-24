// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "esp_system.h"

#include <atomic>

namespace {
std::atomic<uint32_t> randomState{1};
esp_reset_reason_t resetReason = ESP_RST_POWERON;
}  // namespace

// The multiplier of the C standard's example generator, on 32 bits. Any fixed sequence would do.
uint32_t esp_random() {
  uint32_t mixed = randomState.fetch_add(0x9E3779B9U) * 1103515245U;
  mixed ^= mixed >> 16U;
  return mixed * 0x45D9F3BU;
}

void hostSeedRandom(uint32_t seed) { randomState = seed; }
esp_reset_reason_t esp_reset_reason() { return resetReason; }
void hostSetResetReason(esp_reset_reason_t reason) { resetReason = reason; }
