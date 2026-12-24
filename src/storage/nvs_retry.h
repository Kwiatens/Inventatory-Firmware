// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include <cstdint>

namespace inventatory_scan {

// Preferences answers a failed read with the default value, as if the key were missing. So a read that finds
// nothing is repeated before anything is overwritten, erased or asked for again because of it.
template <typename Read>
bool readSucceeds(Read read) {
  constexpr uint8_t kAttempts = 3;
  for (uint8_t attempt = 0; attempt < kAttempts; ++attempt) {
    if (read()) return true;
  }
  return false;
}

}  // namespace inventatory_scan
