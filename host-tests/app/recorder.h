// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Writes down what the firmware does, to compare two versions of it: every drawing command, every request to the PC
// and every write to flash. No times, so code that only moved gives the same files.
#pragma once

#include <cstdio>
#include <string>

class Recorder {
 public:
  explicit Recorder(std::string folder) : folder_(std::move(folder)) {}

  // Three files in the folder: <test>.lcd, <test>.requests and <test>.flash.
  void begin(const std::string& test);
  void end();

 private:
  std::FILE* open(const std::string& file) const;

  std::string folder_;
  std::FILE* lcd_ = nullptr;
  std::FILE* requests_ = nullptr;
  std::FILE* flash_ = nullptr;
};
