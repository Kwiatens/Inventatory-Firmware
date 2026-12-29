// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Pairing: the scanner asks for it when it is not paired, and a half-finished one never counts.
#include "app_test.h"
#include "bench.h"

#include "BLEDevice.h"
#include "InventatoryScanErrorCodes.h"
#include "WiFi.h"
#include "host_firmware_slots.h"
#include "host_freertos.h"

using namespace inventatory_scan;

namespace {
constexpr char kNewToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";
}

APP_TEST(test_app_pairs_with_the_code_on_the_screen) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));

  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
  TEST_ASSERT_FALSE(WiFi.wideChannelAtJoin());
  bench.scanAndPress("1234", "A");
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());

  bench.cutPower();
  bench.powerOnAndConnect();
  TEST_ASSERT_TRUE(bench.shows("Ready to scan"));
}

// Labels that come while it pairs are ignored. Half of one must not turn into another part.
APP_TEST(test_app_a_label_at_the_end_of_the_pairing_is_whole_or_ignored) {
  NEEDS_THE_LOG();
  const auto start = [](Bench& bench) {
    bench.unpair();
    bench.powerOn();
    bench.run(3000);
  };
  unsigned long takes = 0;
  {
    Bench bench;
    start(bench);
    const unsigned long before = millis();
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    while (hostBoard().logText().find("credentials staged") == std::string::npos) bench.run(1);
    takes = millis() - before;
  }
  for (unsigned long moment = takes - 30; moment < takes + 5; ++moment) {
    Bench bench;
    start(bench);
    // One digit in each millisecond, like at 9600 baud.
    bench.later(moment, [] {
      for (const char digit : std::string("56781234\r\n")) {
        hostBoard().scanner.send(std::string(1, digit));
        host_tasks::sleep(1);
      }
    });
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(5000);
    TEST_ASSERT_FALSE_MESSAGE(bench.everShowed("Code 1234"), std::to_string(moment).c_str());
  }
}

APP_TEST(test_app_power_cut_while_pairing) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.unpair();
    bench.powerOn();
    bench.run(1000);
    host_nvs::faults().stopChipAfterWrites = write;
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(20000);
    const bool cut = !bench.isOn();
    host_nvs::reboot();
    if (cut) {
      bench.powerOn();
      bench.run(10000);
      // Paired in full, or not at all. Never a scanner that looks paired and cannot reach the PC.
      if (!bench.shows("Pair this scanner")) {
        TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
        continue;
      }
      TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    }
    TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
    if (!cut) return;
  }
}

// Flash refuses one write. What the scanner shows then is still true after the next start.
APP_TEST(test_app_one_failed_write_while_pairing_is_no_surprise_later) {
  for (long long write = 0;; ++write) {
    Bench bench;
    bench.unpair();
    bench.powerOn();
    bench.run(1000);
    host_nvs::reboot();
    host_nvs::faults().failOneWriteAfter = write;
    TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
    bench.run(20000);
    const bool ready = bench.shows("Ready to scan");
    const auto writes = host_nvs::writes();
    bench.cutPower();
    host_nvs::reboot();
    bench.powerOnAndConnect();
    TEST_ASSERT_EQUAL_MESSAGE(ready, bench.shows("Ready to scan"), std::to_string(write).c_str());
    if (write > writes) return;
  }
}

// Flash that failed once stays partly unread until the scanner starts again, so it does that itself.
APP_TEST(test_app_pairing_can_be_repeated_after_flash_failed) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  host_nvs::reboot();
  host_nvs::faults().losePageAtWrite = 0;
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() == 2 && bench.shows("Pair this scanner"); }));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
}

APP_TEST(test_app_pairing_again_keeps_the_waiting_scans) {
  Bench bench;
  bench.pcRunning(false);
  bench.powerOnAndConnect();
  bench.scanAndPress("1234", "3A");
  bench.run(4000);

  bench.hold("#", 2500);
  TEST_ASSERT_TRUE(bench.shows("Pair with new PC?"));
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pair this scanner"); }, 10000));
  TEST_ASSERT_EQUAL_INT(2, bench.boots());
  EXPECT_TEXT("1234:+3", bench.queue());

  bench.pcRunning(true);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  bench.run(20000);
  EXPECT_TEXT("1234:+3", bench.pc.stock());
}

// The old PC is gone, so the network task keeps looking for it, 3 s at a time.
APP_TEST(test_app_a_new_pc_can_be_paired_at_any_moment_while_the_old_one_is_off) {
  std::string refused;
  for (unsigned long moment = 0; moment < 5000; moment += 500) {
    Bench bench;
    bench.pcRunning(false);
    bench.powerOnAndConnect();
    bench.run(moment);
    bench.hold("#", 2500);
    TEST_ASSERT_TRUE(bench.shows("Pair with new PC?"));
    bench.press('A');
    if (!bench.runUntil([&] { return bench.shows("Pair this scanner"); }, 10000)) refused += std::to_string(moment) + " ";
  }
  EXPECT_TEXT("", refused);
}

APP_TEST(test_app_wrong_pairing_codes_lock_until_a_key_is_pressed) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  for (int attempt = 0; attempt < 3; ++attempt) {
    TEST_ASSERT_FALSE(hostBluetooth().pair(hostBluetooth().passkey + 1U));
    bench.run(200);
  }
  TEST_ASSERT_TRUE(bench.shows("Pairing locked"));
  TEST_ASSERT_FALSE(hostBluetooth().pair(hostBluetooth().passkey));
  bench.press('A');
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
}

APP_TEST(test_app_a_power_off_taken_back_does_not_hide_that_pairing_is_locked) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  for (int attempt = 0; attempt < 3; ++attempt) {
    hostBluetooth().pair(hostBluetooth().passkey + 1U);
    bench.run(200);
  }
  bench.hold("*", 20000);
  bench.run(2000);
  TEST_ASSERT_TRUE(bench.isOn());
  TEST_ASSERT_TRUE(bench.shows("Pairing locked"));
  bench.press('A');
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
}

// Nothing works then but a restart, and that is how the user gets there.
APP_TEST(test_app_powers_off_although_bluetooth_could_not_start) {
  using Fails = HostBluetooth::Fails;
  for (const auto fails : {Fails::Controller, Fails::Stack, Fails::Nothing}) {
    Bench bench;
    bench.unpair();
    // Bluetooth that does not start can be the fault of a new version. Only a working one may stay.
    hostFirmwareSlots().slots[0].state = HostFirmwareSlots::State::New;
    hostBluetooth().fails = fails;
    hostRtosFaults().failNextMutex = fails == Fails::Nothing;
    bench.powerOn();
    TEST_ASSERT_TRUE(bench.shows(kBluetoothStartFailedCode));
    bench.run(40000);
    TEST_ASSERT_TRUE(bench.shows(kBluetoothStartFailedCode));
    // Held for too long, the power off is taken back.
    bench.hold("*", 20000);
    bench.run(1000);
    TEST_ASSERT_TRUE(bench.isOn());
    TEST_ASSERT_TRUE(bench.shows(kBluetoothStartFailedCode));
    bench.hold("*", 5000);
    bench.run(3000);
    TEST_ASSERT_TRUE(bench.lastStop() == host_tasks::ChipStop::DeepSleep);
    TEST_ASSERT_TRUE(hostFirmwareSlots().slots[0].state == HostFirmwareSlots::State::PendingVerify);
  }
}

// The network came too late, so the scanner pairs again. The task is there now and must not go on with the old pairing.
APP_TEST(test_app_a_power_off_taken_back_does_not_disturb_the_pairing) {
  Bench bench;
  hostRtosFaults().delayNextTaskMs = 5000;
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kNetworkStartFailedCode); }, 20000));
  bench.hold("*", 20000);
  bench.run(2000);
  TEST_ASSERT_TRUE(bench.isOn());
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  bench.run(5000);
  bench.scanAndPress("1234", "A");
  bench.run(5000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

APP_TEST(test_app_pairing_opens_again_after_the_five_minutes) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows("Pairing locked"); }, 310000));
  bench.press('A');
  bench.run(60000);
  TEST_ASSERT_TRUE(bench.shows("Pair this scanner"));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
}

APP_TEST(test_app_shows_a_new_code_when_the_pc_left_while_wifi_was_joining) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  bench.wifi(false);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  bench.run(5000);
  hostBluetooth().server.disconnect(0);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.everShowed(kWifiNotJoinedCode); }));
  bench.wifi(true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(std::to_string(hostBluetooth().passkey)); }));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
}

APP_TEST(test_app_pairing_can_be_repeated_after_wifi_failed) {
  Bench bench;
  bench.unpair();
  bench.powerOn();
  bench.run(1000);
  bench.wifi(false);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.shows(kWifiNotJoinedCode); }));
  bench.wifi(true);
  // The PC ends the connection, and the scanner shows a new code.
  hostBluetooth().server.disconnect(0);
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
}

APP_TEST(test_app_the_network_gets_a_second_try) {
  Bench bench;
  hostRtosFaults().failNextTasks = 1;
  bench.powerOnAndConnect();
  TEST_ASSERT_FALSE(bench.everShowed(kNetworkStartFailedCode));
}

// Too little memory for the network task. The scanner says so and asks for a pairing, which starts the network again.
APP_TEST(test_app_pairing_again_helps_when_the_network_could_not_start) {
  Bench bench;
  hostRtosFaults().failNextTasks = 2;
  bench.powerOn();
  bench.run(3000);
  TEST_ASSERT_TRUE(bench.shows(kNetworkStartFailedCode));
  bench.run(5000);
  TEST_ASSERT_TRUE(bench.shows(std::to_string(hostBluetooth().passkey)));
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
  bench.scanAndPress("1234", "A");
  bench.run(3000);
  EXPECT_TEXT("1234:+1", bench.pc.stock());
}

// The pairing code comes back some seconds after the error, and must not cover a pairing that has begun by then.
APP_TEST(test_app_the_code_after_a_network_error_does_not_cover_the_pairing) {
  Bench bench;
  hostRtosFaults().failNextTasks = 2;
  bench.powerOn();
  bench.run(1000);
  // A failed try of the PC brings a new code at once.
  hostBluetooth().server.disconnect(0);
  bench.run(500);
  bench.wifi(false);
  TEST_ASSERT_TRUE(bench.pairFromPc(kNewToken));
  bench.run(8000);
  TEST_ASSERT_TRUE(bench.shows("Connecting to Wi-Fi"));
}
