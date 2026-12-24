// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host FreeRTOS stand-in: tasks run on the virtual clock of host_tasks.h. One tick is one millisecond.
#pragma once

#include "host_tasks.h"

#include <cstdint>
#include <mutex>

using TickType_t = uint32_t;
using BaseType_t = int;
using TaskHandle_t = void*;

constexpr BaseType_t pdPASS = 1;
constexpr BaseType_t pdTRUE = 1;
constexpr BaseType_t pdFALSE = 0;
constexpr TickType_t portMAX_DELAY = 0xFFFFFFFFU;
constexpr TickType_t pdMS_TO_TICKS(uint32_t ms) { return ms; }

// A spinlock on the chip.
using portMUX_TYPE = std::mutex;
#define portMUX_INITIALIZER_UNLOCKED {}
inline void portENTER_CRITICAL(portMUX_TYPE* mux) { mux->lock(); }
inline void portEXIT_CRITICAL(portMUX_TYPE* mux) { mux->unlock(); }
