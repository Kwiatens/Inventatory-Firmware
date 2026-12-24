// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host build: trusts the throwaway key of the package test vectors, so an update can run to its end.
#pragma once

#include "../../../test/firmware_package_vectors.h"

namespace inventatory_scan {

struct HostKeyText {
  char text[2 * sizeof(firmware_vectors::kVectorPublicKeyA) + 1]{};
};

constexpr HostKeyText hostKeyText() {
  HostKeyText key;
  std::size_t next = 0;
  for (const uint8_t byte : firmware_vectors::kVectorPublicKeyA) {
    key.text[next++] = "0123456789abcdef"[byte >> 4U];
    key.text[next++] = "0123456789abcdef"[byte & 0x0FU];
  }
  return key;
}

inline constexpr HostKeyText kHostKeyText = hostKeyText();
constexpr const char* kOtaTrustedKey0 = kHostKeyText.text;
constexpr const char* kOtaTrustedKey1 = "";

}  // namespace inventatory_scan
