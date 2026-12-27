// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "recorder.h"

#include "Preferences.h"
#include "U8g2lib.h"
#include "fake_pc.h"

#include <cstdlib>

std::FILE* Recorder::open(const std::string& file) const {
  std::FILE* opened = std::fopen((folder_ + "/" + file).c_str(), "w");
  if (opened == nullptr) {
    std::perror((folder_ + "/" + file).c_str());
    std::exit(2);
  }
  return opened;
}

void Recorder::begin(const std::string& test) {
  hostPanel().commands = lcd_ = open(test + ".lcd");
  FakePc::requestLog = requests_ = open(test + ".requests");
  host_nvs::writeLog() = flash_ = open(test + ".flash");
}

void Recorder::end() {
  hostPanel().commands = nullptr;
  FakePc::requestLog = nullptr;
  host_nvs::writeLog() = nullptr;
  for (std::FILE* file : {lcd_, requests_, flash_}) std::fclose(file);
}
