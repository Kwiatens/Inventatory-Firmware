// Inventatory Scan R1
// Finds the PCs that run Inventatory in the local network.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only
#pragma once

#include <Arduino.h>

namespace inventatory_scan {

struct PcEndpoint {
  IPAddress ip;
  uint16_t port = 0;
  // Empty when the PC sent one that can't go into a request.
  String name;
};

// Takes the first PC that answers. Without one it takes 3 s, and up to 6 s if the first answer is of no use.
bool findPc(PcEndpoint& pc);
// Always takes 3 s. Goes from the PC in `pc` to the next one, so all of them get their turn. With only one PC that is
// the same again.
bool findNextPc(PcEndpoint& pc);

}  // namespace inventatory_scan
