// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The clock and the two cores. Core 1 is the thread that runs the test, and every FreeRTOS task gets a
// thread of its own. Time is virtual: it moves only when all of them sleep, to the next moment one of them
// wakes. So a test never waits, and a busy computer cannot cause a timeout.
//
// Two ways to run the tasks:
//   In turns, the default: one at a time, always in the same order. A test gives the same result every time.
//   In parallel: tasks that are awake at the same moment really run at the same time. The clock then uses
//   only relaxed atomics, so it does not put the cores in order and ThreadSanitizer sees every data race.
#pragma once

namespace host_tasks {

// Why the chip stopped. Thrown through the firmware, because on the chip these calls never return.
enum class ChipStop { Restart, DeepSleep, Rollback, PowerCut };

unsigned long now();
void sleep(unsigned long ms);

// Stops the chip from whichever core calls it.
[[noreturn]] void stopChip(ChipStop why);

using Entry = void (*)(void* context);
void start(Entry entry, void* context);
// Called by a task: ends it.
[[noreturn]] void endThisTask();
// Ends every task, as a reset does, and starts the clock of the next boot at zero. Call from core 1.
void reset();

void runInParallel(bool parallel);
bool parallel();
// Which core goes first when both wake at the same moment. Only for tasks that run in turns.
void runCore0First(bool first);

}  // namespace host_tasks
