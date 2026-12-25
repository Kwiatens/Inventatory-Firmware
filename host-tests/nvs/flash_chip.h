// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// A flash chip with the two NVS partitions of the scanner. It can only clear bits, as the real one, and any access
// can fail. The NVS library of ESP-IDF works on it unchanged.
#pragma once

#include <functional>
#include <optional>
#include <string>
#include <vector>

namespace flash_chip {

enum class Fault {
  OneRead,          // one read fails, then all is well again
  OneWrite,         // one write or erase fails, then all is well again
  Dead,             // nothing works from there on
  WritesDead,       // reads go on, no write or erase works from there on
  PowerCut,         // the power goes before a write
  PowerCutInWrite,  // the power goes when half of a write is done
};
const std::vector<Fault> kEveryFault = {Fault::OneRead,    Fault::OneWrite, Fault::Dead,
                                        Fault::WritesDead, Fault::PowerCut, Fault::PowerCutInWrite};

// An erased chip that works. partitions.csv gives the queue 64 pages, but empty ones only cost time here: NVS reads all
// of them at every opening.
constexpr int kQueuePages = 10;
void replace(int queuePages = kQueuePages);
// The library loses what it had in RAM. Flash stays as it is.
void restart();
void workAgain();

// A fault that comes after some good accesses.
class Failure {
 public:
  struct Second {
    Fault fault;
    long long good;
  };

  Failure(Fault fault, long long good) : fault_(fault), good_(good) {}
  // The first fault must be OneRead or OneWrite.
  Failure followedBy(Second second) const {
    auto both = *this;
    both.second_ = second;
    return both;
  }

  // Runs the job until it ends, the power goes, or NVS restarts the chip. A fault that is not over goes on after it.
  void during(const std::function<void()>& job) const;
  // The scanner runs on, and flash works again.
  bool isOver() const { return fault_ == Fault::OneRead || fault_ == Fault::OneWrite; }
  bool isForGood() const { return fault_ == Fault::Dead || fault_ == Fault::WritesDead; }

 private:
  Fault fault_;
  long long good_;
  std::optional<Second> second_;
};

// Repeats a round with every fault at access 0, 1, 2 and so on, until a whole round needs no more. The round says
// what went wrong, or nothing. Returns the first answer, with its fault.
std::string firstBrokenPromise(const std::vector<Fault>& faults, const std::function<std::string(const Failure&)>& round);
// The same with two failures: one read or write, and one write soon after it.
std::string firstBrokenPromiseAfterTwo(const std::function<std::string(const Failure&)>& round);

}  // namespace flash_chip
