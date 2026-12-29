// Inventatory Scan R1
// Finds the PCs that run Inventatory in the local network.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <Arduino.h>

#include <vector>

namespace inventatory_scan {

struct PcEndpoint {
  IPAddress ip;
  uint16_t port = 0;
  // Empty when the PC sent one that can't go into a request.
  String name;
};

// Both give every address of the PCs they found. A PC with a VPN or Docker has several, and not all of them work.

// Ends with the first PC that answers. Without one it takes 3 s, and up to 6 s if the first answer is of no use.
std::vector<PcEndpoint> findFirstPc();
// Always takes 3 s.
std::vector<PcEndpoint> findAllPcs();

}  // namespace inventatory_scan
