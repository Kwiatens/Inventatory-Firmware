// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The pairing on the real NVS library, on a chip whose flash fails.
#include "Preferences.h"
#include "flash_chip.h"
#include "nvs.h"
#include "setup/setup_state_store.h"

#include <unity.h>

#include <algorithm>
#include <cstdint>
#include <string>

using namespace inventatory_scan;

void runPairingOnNvsTests();

namespace {

ProvisionedSettings pairing(char digit) {
  ProvisionedSettings settings;
  settings.wifiSsid = String((std::string("Net ") + digit).c_str());
  settings.wifiPassword = String((std::string("password ") + digit).c_str());
  settings.deviceToken = String(std::string(64, digit).c_str());
  return settings;
}

bool same(const ProvisionedSettings& left, const ProvisionedSettings& right) {
  return left.wifiSsid == right.wifiSsid && left.wifiPassword == right.wifiPassword &&
         left.deviceToken == right.deviceToken;
}

void switchOffAndOn() {
  flash_chip::workAgain();
  flash_chip::restart();
}

// The next start finds the old pairing, the new one, or none and asks for it. Parts of both would connect to nothing.
void test_pairing_is_never_a_mix_of_two() {
  const auto broken =
      flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [](const flash_chip::Failure& failure) -> std::string {
        flash_chip::replace();
        bool saved = false;
        {
          SetupStateStore store;
          if (!store.begin() || !store.save(pairing('1'))) return "the first pairing failed";
          failure.during([&] { saved = store.save(pairing('2')); });
        }
        switchOffAndOn();
        SetupStateStore store;
        ProvisionedSettings found;
        if (!store.begin()) return "the store does not open";
        if (!store.load(found)) return saved ? "a saved pairing is gone" : "";
        if (saved) return same(found, pairing('2')) ? "" : "a saved pairing is not the one that is there";
        return same(found, pairing('1')) || same(found, pairing('2')) ? "" : "parts of two pairings";
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// A page has 126 entries, and a copy that a failure leaves behind survives only on another page than the new one.
void fillPageExceptFor(int entries) {
  Preferences other;
  other.begin("other");
  nvs_stats_t stats;
  nvs_get_stats(nullptr, &stats);
  const auto written = static_cast<int>(stats.used_entries);
  for (int entry = written + 2; entry < 126 - entries; ++entry) other.putUInt("value", static_cast<uint32_t>(entry));
}

// The PC refuses a request number that it has seen. Flash gets one entry for every 32 numbers.
void test_request_numbers_never_come_back() {
  const auto broken =
      flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [](const flash_chip::Failure& failure) -> std::string {
        flash_chip::replace();
        std::uint64_t highest = 0;
        const auto take = [&highest](SetupStateStore& store, int times) {
          std::uint64_t number = 0;
          while (times-- > 0) {
            if (store.reserveTransportCounter(number)) highest = std::max(highest, number);
          }
        };
        {
          SetupStateStore store;
          if (!store.begin() || !store.save(pairing('1'))) return "the pairing failed";
          take(store, 40);
          fillPageExceptFor(4);
          failure.during([&] { take(store, 32 * 8); });
        }
        switchOffAndOn();
        SetupStateStore store;
        std::uint64_t next = 0;
        if (!store.begin() || !store.reserveTransportCounter(next)) return "no number after a restart";
        return next > highest ? "" : "number " + std::to_string(next) + " after " + std::to_string(highest);
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

}  // namespace

void runPairingOnNvsTests() {
  RUN_TEST(test_pairing_is_never_a_mix_of_two);
  RUN_TEST(test_request_numbers_never_come_back);
}
