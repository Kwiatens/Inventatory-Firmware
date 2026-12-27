// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "host_tasks.h"

#include <algorithm>
#include <array>
#include <atomic>
#include <condition_variable>
#include <exception>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

namespace host_tasks {

namespace {

constexpr auto kRelaxed = std::memory_order_relaxed;
using Moment = unsigned long long;
constexpr Moment kNever = ~0ULL;

struct TaskEnded {};

struct Task {
  std::atomic<Moment> wakeAt{0};
  std::condition_variable turn;
  std::thread thread;
};

// Slot 0 is core 1, the thread of the test.
constexpr std::size_t kMaxTasks = 8;
std::array<Task, kMaxTasks> tasks;
std::atomic<std::size_t> taskCount{1};
thread_local std::size_t self = 0;

std::atomic<Moment> clockMs{0};
std::atomic<bool> resetting{false};
// Set by the core that stopped the chip; the other core stops at its next sleep.
constexpr int kStillRunning = -1;
std::atomic<int> stoppedBy{kStillRunning};
bool parallelTasks = false;
bool core0First = false;

// Only for tasks that run in turns: whose turn it is.
std::mutex gate;
std::size_t running = 0;

std::size_t nextToWake() {
  std::size_t best = 0;
  for (std::size_t index = 1; index < taskCount.load(kRelaxed); ++index) {
    const auto wake = tasks[index].wakeAt.load(kRelaxed);
    const auto earliest = tasks[best].wakeAt.load(kRelaxed);
    if (wake < earliest || (wake == earliest && core0First)) best = index;
  }
  return best;
}

// Reads each time once. The other tasks run meanwhile, and a second look could find another time.
Moment earliestWake() {
  Moment earliest = kNever;
  for (std::size_t index = 0; index < taskCount.load(kRelaxed); ++index) {
    earliest = std::min(earliest, tasks[index].wakeAt.load(kRelaxed));
  }
  return earliest;
}

void passTurn(std::unique_lock<std::mutex>& lock) {
  const auto next = nextToWake();
  clockMs.store(std::max(clockMs.load(kRelaxed), tasks[next].wakeAt.load(kRelaxed)), kRelaxed);
  if (next == self) return;
  running = next;
  tasks[next].turn.notify_one();
  if (tasks[self].wakeAt.load(kRelaxed) == kNever) return;
  tasks[self].turn.wait(lock, [] { return running == self; });
}

void sleepInParallel() {
  const auto wakeAt = tasks[self].wakeAt.load(kRelaxed);
  while (!resetting.load(kRelaxed)) {
    auto current = clockMs.load(kRelaxed);
    if (current >= wakeAt) return;
    // A task whose time has come is running, or about to, so the clock waits for it.
    const auto earliest = earliestWake();
    if (earliest > current) {
      clockMs.compare_exchange_strong(current, earliest, kRelaxed);
    } else {
      std::this_thread::yield();
    }
  }
}

void leaveIfStopped() {
  const int reason = stoppedBy.load(kRelaxed);
  if (self != 0 && (resetting.load(kRelaxed) || reason != kStillRunning)) throw TaskEnded{};
  if (self == 0 && reason != kStillRunning) throw static_cast<ChipStop>(reason);
}

void runTask(std::size_t slot, Entry entry, void* context) {
  self = slot;
  if (!parallelTasks) {
    std::unique_lock<std::mutex> lock(gate);
    tasks[self].turn.wait(lock, [] { return running == self; });
  }
  try {
    leaveIfStopped();
    entry(context);
  } catch (const TaskEnded&) {
  } catch (const ChipStop&) {
  }
  std::unique_lock<std::mutex> lock(gate, std::defer_lock);
  if (!parallelTasks) lock.lock();
  tasks[self].wakeAt.store(kNever, kRelaxed);
  if (parallelTasks) return;
  if (resetting.load(kRelaxed)) {
    running = 0;
    tasks[0].turn.notify_one();
  } else {
    passTurn(lock);
  }
}

}  // namespace

unsigned long long uptime() { return clockMs.load(kRelaxed); }
unsigned long now() { return static_cast<unsigned long>(uptime()); }
void skip(unsigned long ms) { clockMs.store(uptime() + ms, kRelaxed); }

void sleep(unsigned long ms) {
  leaveIfStopped();
  tasks[self].wakeAt.store(uptime() + ms, kRelaxed);
  if (parallelTasks) {
    sleepInParallel();
  } else {
    std::unique_lock<std::mutex> lock(gate);
    passTurn(lock);
  }
  leaveIfStopped();
}

void stopChip(ChipStop why) {
  stoppedBy.store(static_cast<int>(why), kRelaxed);
  if (self == 0) throw why;
  throw TaskEnded{};
}

void start(Entry entry, void* context) {
  const auto slot = taskCount.load(kRelaxed);
  if (slot == kMaxTasks) std::terminate();
  tasks[slot].wakeAt.store(uptime(), kRelaxed);
  taskCount.store(slot + 1, kRelaxed);
  tasks[slot].thread = std::thread(runTask, slot, entry, context);
}

void endThisTask() { throw TaskEnded{}; }

void reset() {
  resetting.store(true, kRelaxed);
  for (std::size_t slot = 1; slot < taskCount.load(kRelaxed); ++slot) {
    if (!parallelTasks) {
      std::unique_lock<std::mutex> lock(gate);
      if (tasks[slot].wakeAt.load(kRelaxed) != kNever) {
        running = slot;
        tasks[slot].turn.notify_one();
        tasks[0].turn.wait(lock, [] { return running == 0; });
      }
    }
    tasks[slot].thread.join();
  }
  taskCount.store(1, kRelaxed);
  tasks[0].wakeAt.store(0, kRelaxed);
  clockMs.store(0, kRelaxed);
  stoppedBy.store(kStillRunning, kRelaxed);
  resetting.store(false, kRelaxed);
}

void runInParallel(bool value) { parallelTasks = value; }
bool parallel() { return parallelTasks; }
void runCore0First(bool first) { core0First = first; }

}  // namespace host_tasks
