// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "host_freertos.h"

#include "freertos/semphr.h"
#include "freertos/task.h"

#include <list>
#include <utility>

namespace {
std::list<HostSemaphore> semaphores;
}

HostRtosFaults& hostRtosFaults() {
  static HostRtosFaults faults;
  return faults;
}

void freeHostSemaphores() { semaphores.clear(); }

SemaphoreHandle_t xSemaphoreCreateMutex() {
  if (std::exchange(hostRtosFaults().failNextMutex, false)) return nullptr;
  return &semaphores.emplace_back();
}

void vSemaphoreDelete(SemaphoreHandle_t) {}

BaseType_t xSemaphoreTake(SemaphoreHandle_t semaphore, TickType_t ticks) {
  for (TickType_t waited = 0;; ++waited) {
    if (semaphore->mutex.try_lock()) return pdTRUE;
    if (ticks != portMAX_DELAY && waited >= ticks) return pdFALSE;
    host_tasks::sleep(1);
  }
}

BaseType_t xTaskCreatePinnedToCore(void (*entry)(void*), const char*, uint32_t, void* context, int,
                                   TaskHandle_t* created, int) {
  if (hostRtosFaults().failNextTasks > 0) {
    --hostRtosFaults().failNextTasks;
    return pdFALSE;
  }
  if (created != nullptr) *created = context;
  static void (*taskEntry)(void*);
  static unsigned long delayMs;
  taskEntry = entry;
  delayMs = std::exchange(hostRtosFaults().delayNextTaskMs, 0UL);
  host_tasks::start([](void* taskContext) {
    if (delayMs > 0) host_tasks::sleep(delayMs);
    taskEntry(taskContext);
  }, context);
  return pdPASS;
}
