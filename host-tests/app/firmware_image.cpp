// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "firmware_image.h"

#include "host_firmware_slots.h"

#include <dlfcn.h>

#include <cstddef>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <filesystem>
#include <string>

namespace {

// It is built next to this program. The full path, because AddressSanitizer calls dlopen() from a library of
// its own, which does not know this program's search path.
const std::string& libraryPath() {
  static const std::string path = std::filesystem::read_symlink("/proc/self/exe").replace_filename("libfirmware.so");
  return path;
}

[[noreturn]] void giveUp(const char* what) {
  const char* reason = dlerror();
  std::fprintf(stderr, "%s: %s\n", what, reason != nullptr ? reason : "no reason given");
  std::abort();
}

template <typename Function>
Function find(void* library, const char* name) {
  void* symbol = dlsym(library, name);
  if (symbol == nullptr) giveUp(name);
  return reinterpret_cast<Function>(symbol);
}

using RtcMemory = char* (*)(std::size_t* bytes);

}  // namespace

void FirmwareImage::load(bool keepRtcMemory) {
  unload();
  library_ = dlopen(libraryPath().c_str(), RTLD_NOW | RTLD_LOCAL);
  if (library_ == nullptr) giveUp("cannot load the firmware");
  // setup() and loop() are C++ functions, so these are their compiled names.
  setup_ = find<void (*)()>(library_, "_Z5setupv");
  loop_ = find<void (*)()>(library_, "_Z4loopv");
  std::size_t bytes = 0;
  char* memory = find<RtcMemory>(library_, "hostRtcMemory")(&bytes);
  if (keepRtcMemory && rtcMemory_.size() == bytes) std::memcpy(memory, rtcMemory_.data(), bytes);

  // The Arduino core confirms a new image before setup(), unless the firmware says it does that itself.
  const auto later = reinterpret_cast<bool (*)()>(dlsym(library_, "verifyRollbackLater"));
  auto& slot = hostFirmwareSlots().slots[hostFirmwareSlots().running];
  if (slot.state == HostFirmwareSlots::State::PendingVerify && (later == nullptr || !later())) {
    slot.state = HostFirmwareSlots::State::Valid;
  }
}

void FirmwareImage::unload() {
  if (library_ == nullptr) return;
  std::size_t bytes = 0;
  const char* memory = find<RtcMemory>(library_, "hostRtcMemory")(&bytes);
  rtcMemory_.assign(memory, bytes);
  dlclose(library_);
  library_ = nullptr;
  // If something still holds the library, its variables would survive the reset.
  if (dlopen(libraryPath().c_str(), RTLD_NOW | RTLD_NOLOAD) != nullptr) giveUp("the firmware did not unload");
}
