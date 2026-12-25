// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include <unity.h>

void runQueueOnNvsTests();
void runPairingOnNvsTests();

void setUp() {}
void tearDown() {}

int main() {
  UNITY_BEGIN();
  runQueueOnNvsTests();
  runPairingOnNvsTests();
  return UNITY_END();
}
