// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "freertos/FreeRTOS.h"

#include <mutex>

struct HostSemaphore {
  std::mutex mutex;
};
using SemaphoreHandle_t = HostSemaphore*;

// Null when a test lets the allocation fail. Freed at the next reset, as on the chip.
SemaphoreHandle_t xSemaphoreCreateMutex();
void vSemaphoreDelete(SemaphoreHandle_t semaphore);
BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks);
inline BaseType_t xSemaphoreGive(SemaphoreHandle_t semaphore) {
  semaphore->mutex.unlock();
  return pdTRUE;
}
