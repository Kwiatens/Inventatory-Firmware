// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The pairing and the request number on the real NVS library, on a chip whose flash fails.
#include "Preferences.h"
#include "flash_chip.h"
#include "nvs.h"
#include "setup/setup_state_store.h"
#include "storage/battery_state_store.h"
#include "storage/device_settings_store.h"

#include <unity.h>

#include <algorithm>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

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

// The battery state lies next to the pairing and changes all the time, so the pairing ends up on an older page.
void saveBatteryState(BatteryStateStore& battery, int times) {
  static uint32_t charge = 0;
  BatteryGaugeState state;
  while (times-- > 0) {
    state.chargePpm = ++charge % kBatteryChargePpmFull;
    battery.save(state);
  }
}

std::unique_ptr<SetupStateStore> pairedScanner(int batteryStates) {
  flash_chip::replace();
  auto store = std::make_unique<SetupStateStore>();
  TEST_ASSERT_TRUE(store->begin() && store->save(pairing('1')));
  BatteryStateStore battery;
  TEST_ASSERT_TRUE(battery.begin());
  saveBatteryState(battery, batteryStates);
  return store;
}

// The first page ends between the name of the network and its password. Then many other values change, so NVS moves the
// name to a page behind the password.
std::unique_ptr<SetupStateStore> pairedScannerWithTheNameBehind() {
  flash_chip::replace();
  BatteryStateStore battery;
  TEST_ASSERT_TRUE(battery.begin());
  saveBatteryState(battery, 117);
  auto store = std::make_unique<SetupStateStore>();
  TEST_ASSERT_TRUE(store->begin() && store->save(pairing('1')));
  Preferences others;
  TEST_ASSERT_TRUE(others.begin("others"));
  std::uint32_t random = 7;
  for (std::uint32_t change = 0; change < 400; ++change) {
    random = random * 1103515245U + 12345U;
    others.putUInt(std::to_string((random >> 16) % 220).c_str(), change);
  }
  return store;
}

// None, up to the end of the first page, and more than all pages.
constexpr int kBatteryStates[] = {0, 113, 600};

// The next start finds the old pairing, the new one, or none and asks for it. Parts of both would connect to nothing.
void expectNoMixAfterPairingAgain(const std::function<std::unique_ptr<SetupStateStore>()>& pairedBefore) {
  const auto broken =
      flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
        auto store = pairedBefore();
        bool saved = false;
        failure.during([&] { saved = store->save(pairing('2')); });
        store.reset();
        switchOffAndOn();
        SetupStateStore next;
        ProvisionedSettings found;
        if (!next.open(found)) return saved ? "a saved pairing is gone" : "";
        if (saved) return same(found, pairing('2')) ? "" : "a saved pairing is not the one that is there";
        return same(found, pairing('1')) || same(found, pairing('2')) ? "" : "parts of two pairings";
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

void test_pairing_is_never_a_mix_of_two() {
  for (const int batteryStates : kBatteryStates) {
    expectNoMixAfterPairingAgain([batteryStates] { return pairedScanner(batteryStates); });
  }
}

void test_pairing_is_never_a_mix_when_its_values_lie_apart() {
  expectNoMixAfterPairingAgain(pairedScannerWithTheNameBehind);
}

// One failed read at the start does not make a paired scanner ask for a pairing. When flash is dead and it does ask,
// the pairing that the owner makes then is the one that stays.
void test_a_start_finds_the_pairing() {
  for (const int batteryStates : kBatteryStates) {
    const auto broken =
        flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
          pairedScanner(batteryStates).reset();
          bool asked = false;
          bool saved = false;
          failure.during([&] {
            flash_chip::restart();
            SetupStateStore store;
            ProvisionedSettings found;
            asked = !store.open(found);
            if (asked) saved = store.save(pairing('2'));
          });
          if (asked && failure.isOver()) return "a paired scanner asks for a pairing";
          switchOffAndOn();
          SetupStateStore next;
          ProvisionedSettings found;
          if (!next.open(found)) return "the pairing is gone";
          return same(found, pairing(saved ? '2' : '1')) ? "" : "another pairing is there";
        });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

// Pairing again failed, so the owner does it once more and flash is good. No value of the earlier ones may come back.
void test_a_pairing_made_after_a_failed_one_stays() {
  for (const int batteryStates : kBatteryStates) {
    for (const bool wasFinished : {true, false}) {
      const auto broken =
          flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
            auto store = pairedScanner(batteryStates);
            if (!wasFinished) store->savePending(pairing('1'));
            failure.during([&] { store->save(pairing('2')); });
            store.reset();
            switchOffAndOn();
            {
              SetupStateStore next;
              ProvisionedSettings found;
              if (next.open(found)) return "";
              if (!next.save(pairing('3'))) return "no pairing is possible any more";
            }
            for (int start = 0; start < 2; ++start) {
              switchOffAndOn();
              SetupStateStore next;
              ProvisionedSettings found;
              if (!next.open(found)) return "the new pairing is gone";
              if (!same(found, pairing('3'))) return "an earlier pairing is back";
            }
            return "";
          });
      TEST_ASSERT_EQUAL_STRING("", broken.c_str());
    }
  }
}

// After a failed write NVS cannot use that page. When something else takes the last free page then, the next start cannot
// open the partition any more. The battery state is saved all day long, and a setting now and then.
void test_other_values_never_cost_the_pairing() {
  const auto broken = flash_chip::firstBrokenPromise({flash_chip::Fault::OneWrite}, [](const flash_chip::Failure& failure) {
    auto store = pairedScanner(0);
    // The radio keeps its calibration there.
    const std::vector<std::uint8_t> calibration(1904, 0x5A);
    Preferences radio;
    TEST_ASSERT_TRUE(radio.begin("phy") && radio.putBytes("cal_data", calibration.data(), calibration.size()) > 0);
    BatteryStateStore battery;
    TEST_ASSERT_TRUE(battery.begin());
    saveBatteryState(battery, 300);
    DeviceSettingsStore settings;
    TEST_ASSERT_TRUE(settings.begin());
    failure.during([&] {
      saveBatteryState(battery, 200);
      settings.saveContrast(31);
      settings.saveBatteryCapacity(1234);
    });
    store.reset();
    switchOffAndOn();
    SetupStateStore next;
    ProvisionedSettings found;
    return std::string(next.open(found) && same(found, pairing('1')) ? "" : "the pairing is gone");
  });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// The owner erases the pairing. When the scanner says that it is gone, no later start may find it. The failure can also
// come some time before that: until the next start NVS does not see what lies on that page.
void expectErasedPairingStaysAway(const std::function<std::unique_ptr<SetupStateStore>()>& pairedBefore) {
  const auto broken =
      flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
        auto store = pairedBefore();
        BatteryStateStore battery;
        TEST_ASSERT_TRUE(battery.begin());
        bool erased = false;
        failure.during([&] {
          saveBatteryState(battery, 1);
          erased = store->clear();
        });
        store.reset();
        for (int start = 0; start < 2; ++start) {
          switchOffAndOn();
          SetupStateStore next;
          ProvisionedSettings found;
          if (!next.open(found)) continue;
          if (erased) return "an erased pairing is back";
          if (!same(found, pairing('1'))) return "a part of the pairing is left";
        }
        return "";
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

void test_an_erased_pairing_does_not_come_back() {
  for (const int batteryStates : kBatteryStates) {
    expectErasedPairingStaysAway([batteryStates] { return pairedScanner(batteryStates); });
  }
  expectErasedPairingStaysAway(pairedScannerWithTheNameBehind);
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
  RUN_TEST(test_pairing_is_never_a_mix_when_its_values_lie_apart);
  RUN_TEST(test_a_start_finds_the_pairing);
  RUN_TEST(test_a_pairing_made_after_a_failed_one_stays);
  RUN_TEST(test_other_values_never_cost_the_pairing);
  RUN_TEST(test_an_erased_pairing_does_not_come_back);
  RUN_TEST(test_request_numbers_never_come_back);
}
