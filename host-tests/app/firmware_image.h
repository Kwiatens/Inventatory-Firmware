// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The real firmware, src/main.cpp included, built as a library. A reset on the chip loads every variable
// afresh. Here the library is unloaded and loaded again, so nothing survives by accident.
#pragma once

#include <string>

class FirmwareImage {
 public:
  FirmwareImage() = default;
  ~FirmwareImage() { unload(); }
  FirmwareImage(const FirmwareImage&) = delete;
  FirmwareImage& operator=(const FirmwareImage&) = delete;

  // Loads it with the RTC memory of the last run, or with zeros after a power cut.
  void load(bool keepRtcMemory);
  void unload();
  bool loaded() const { return library_ != nullptr; }

  void setup() { setup_(); }
  void loop() { loop_(); }

 private:
  void* library_ = nullptr;
  std::string path_;
  void (*setup_)() = nullptr;
  void (*loop_)() = nullptr;
  std::string rtcMemory_;
};
