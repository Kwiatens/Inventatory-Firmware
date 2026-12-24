// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Linked into the firmware library: tells the bench where the firmware keeps its RTC memory.
#include <cstddef>

// The linker sets these to the ends of the section that RTC_DATA_ATTR names.
extern "C" char __start_rtc_data[];
extern "C" char __stop_rtc_data[];

extern "C" char* hostRtcMemory(std::size_t* bytes) {
  *bytes = static_cast<std::size_t>(__stop_rtc_data - __start_rtc_data);
  return __start_rtc_data;
}
