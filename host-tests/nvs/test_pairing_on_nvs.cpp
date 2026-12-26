// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// The pairing and the request number on the real NVS library, on a chip whose flash fails.
#include "Preferences.h"
#include "flash_chip.h"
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

// It takes half a page of "nvs".
void keepRadioCalibration() {
  const std::vector<std::uint8_t> calibration(1904, 0x5A);
  Preferences radio;
  TEST_ASSERT_TRUE(radio.begin("phy") && radio.putBytes("cal_data", calibration.data(), calibration.size()) > 0);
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
    keepRadioCalibration();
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

// The PC refuses a request number that it has seen, and a scanner that gets none is offline.
void test_request_numbers_go_up_after_every_start() {
  for (const int batteryStates : kBatteryStates) {
    const auto broken =
        flash_chip::firstBrokenPromise(flash_chip::kEveryFault, [&](const flash_chip::Failure& failure) -> std::string {
          std::uint64_t highest = 0;
          std::string wrong;
          const auto use = [&](int numbers) {
            SetupStateStore store;
            ProvisionedSettings found;
            BatteryStateStore battery;
            if (!store.open(found) || !battery.begin()) return;
            for (int turn = 0; turn < numbers; ++turn) {
              std::uint64_t number = 0;
              if (!store.reserveTransportCounter(number)) {
                wrong = "no number";
              } else if (number <= highest) {
                wrong = "number " + std::to_string(number) + " after " + std::to_string(highest);
              }
              highest = std::max(highest, number);
              if (turn % 32 == 0) saveBatteryState(battery, 1);
            }
          };
          pairedScanner(0).reset();
          use(1);
          BatteryStateStore battery;
          battery.begin();
          saveBatteryState(battery, batteryStates);
          failure.during([&] {
            flash_chip::restart();
            use(32 * 5);
          });
          for (int start = 0; start < 5; ++start) {
            switchOffAndOn();
            const auto before = highest;
            use(1);
            if (highest == before) return "no number after a restart";
          }
          return wrong;
        });
    TEST_ASSERT_EQUAL_STRING("", broken.c_str());
  }
}

// A failed write can leave the old number behind. A full day of battery states moves the new one to a later page, and
// then a start finds the old one first. Our own stores are quiet while flash does not answer. The Wi-Fi driver is not.
void test_request_numbers_go_up_when_an_old_one_was_left_behind() {
  constexpr int kStatesInADay = 130;
  // From here a second try is needed until the old number is gone.
  constexpr int kStatesBefore = 60;
  const auto broken = flash_chip::firstBrokenPromise(
      {flash_chip::Fault::OneRead, flash_chip::Fault::OneWrite},
      [](const flash_chip::Failure& failure) -> std::string {
        std::uint64_t highest = 0;
        std::string wrong;
        const auto day = [&] {
          SetupStateStore store;
          ProvisionedSettings found;
          BatteryStateStore battery;
          std::uint64_t number = 0;
          if (!store.open(found) || !battery.begin() || !store.reserveTransportCounter(number)) return;
          if (number <= highest) wrong = "number " + std::to_string(number) + " after " + std::to_string(highest);
          highest = std::max(highest, number);
          Preferences driver;
          driver.begin("nvs.net80211");
          driver.putUInt("channel", static_cast<std::uint32_t>(highest));
          saveBatteryState(battery, kStatesInADay);
        };
        pairedScanner(kStatesBefore).reset();
        day();
        failure.during([&] {
          flash_chip::restart();
          day();
        });
        for (int start = 0; start < 8; ++start) {
          switchOffAndOn();
          day();
        }
        return wrong;
      });
  TEST_ASSERT_EQUAL_STRING("", broken.c_str());
}

// The number is saved at every start. When that fails with only one free page left, another try would take it. The
// battery states move the number through a whole page of 126 values.
void test_saving_the_request_number_never_costs_the_pairing() {
  for (int batteryStates = 380; batteryStates < 380 + 126; ++batteryStates) {
    const auto broken =
        flash_chip::firstBrokenPromise({flash_chip::Fault::OneWrite}, [&](const flash_chip::Failure& failure) {
          auto store = pairedScanner(0);
          keepRadioCalibration();
          BatteryStateStore battery;
          battery.begin();
          saveBatteryState(battery, batteryStates);
          ProvisionedSettings found;
          failure.during([&] {
            flash_chip::restart();
            store = std::make_unique<SetupStateStore>();
            store->open(found);
          });
          switchOffAndOn();
          SetupStateStore next;
          return std::string(next.open(found) ? "" : "the pairing is gone");
        });
    TEST_ASSERT_EQUAL_STRING_MESSAGE("", broken.c_str(), std::to_string(batteryStates).c_str());
  }
}

}  // namespace

void runPairingOnNvsTests() {
  RUN_TEST(test_pairing_is_never_a_mix_of_two);
  RUN_TEST(test_pairing_is_never_a_mix_when_its_values_lie_apart);
  RUN_TEST(test_a_start_finds_the_pairing);
  RUN_TEST(test_a_pairing_made_after_a_failed_one_stays);
  RUN_TEST(test_other_values_never_cost_the_pairing);
  RUN_TEST(test_an_erased_pairing_does_not_come_back);
  RUN_TEST(test_request_numbers_go_up_after_every_start);
  RUN_TEST(test_request_numbers_go_up_when_an_old_one_was_left_behind);
  RUN_TEST(test_saving_the_request_number_never_costs_the_pairing);
}
