// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// What a test can make fail in FreeRTOS, and what a reset frees.
#pragma once

struct HostRtosFaults {
  bool failNextTask = false;
  bool failNextMutex = false;
  // The next task starts this much later.
  unsigned long delayNextTaskMs = 0;
};
HostRtosFaults& hostRtosFaults();
void freeHostSemaphores();
