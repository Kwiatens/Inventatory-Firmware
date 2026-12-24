// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "freertos/FreeRTOS.h"

BaseType_t xTaskCreatePinnedToCore(void (*entry)(void*), const char* name, uint32_t stackBytes, void* context,
                                   int priority, TaskHandle_t* created, int core);
inline void vTaskDelay(TickType_t ticks) { host_tasks::sleep(ticks); }
// Only ever called by a task on itself, and never returns.
[[noreturn]] inline void vTaskDelete(TaskHandle_t) { host_tasks::endThisTask(); }
