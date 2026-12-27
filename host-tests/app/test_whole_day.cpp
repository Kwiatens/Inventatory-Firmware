// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// One scanner from the box to the evening, through every mode and every screen. Recorded with --record, it shows
// whether a change that should change nothing really does.
#include "app_test.h"
#include "bench.h"

#include "BLEDevice.h"
#include "InventatoryScanErrorCodes.h"
#include "host_firmware_slots.h"

#include <string>

using namespace inventatory_scan;
using host_tasks::ChipStop;

namespace {

constexpr char kToken[] = "ffeeddccbbaa99887766554433221100ffeeddccbbaa99887766554433221100";
constexpr char kDigiKeyBag[] = "[)>\x1e" "06\x1d" "P311-10.0KHRCT-ND\x1d" "1PRC0603FR-0710KL\x1d" "Q50\x1e\x04";
// The bag as it arrives on the PC, without its amount.
const std::string kBagCode = R"([)>\u001e06\u001dP311-10.0KHRCT-ND\u001d1PRC0603FR-0710KL\u001e\u0004)";
constexpr char kTmeLabel[] = "QTY:5 PN:0ZCM0010FF2G MPN:0ZCM0010FF2G https://www.tme.eu/details/0ZCM0010FF2G";
const std::string kTmeCode = "PN:0ZCM0010FF2G MPN:0ZCM0010FF2G";
constexpr unsigned long kMinute = 60000;

// Fails with the line of the step that waited.
void waitFor(Bench& bench, const std::string& text, unsigned long limitMs = kMinute, int line = __builtin_LINE()) {
  if (!bench.runUntil([&] { return bench.shows(text); }, limitMs)) expectText(text, bench.screen(), line);
}

// Presses one key after the other. The last one must open this screen.
void pressTo(Bench& bench, const std::string& keys, const std::string& screen, int line = __builtin_LINE()) {
  for (const char key : keys) bench.press(key);
  waitFor(bench, screen, 1000, line);
}

void pairForTheFirstTime(Bench& bench) {
  bench.unpair();
  bench.powerOn();
  waitFor(bench, "Pair this scanner");
  for (int attempt = 0; attempt < 3; ++attempt) {
    hostBluetooth().pair(hostBluetooth().passkey + 1U);
    bench.run(200);
  }
  waitFor(bench, "Pairing locked");
  pressTo(bench, "A", "Pair this scanner");
  bench.wifi(false);
  TEST_ASSERT_TRUE(bench.pairFromPc(kToken));
  waitFor(bench, "Connecting to Wi-Fi");
  waitFor(bench, kWifiNotJoinedCode);
  bench.wifi(true);
  hostBluetooth().server.disconnect(0);
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.pairFromPc(kToken));
  waitFor(bench, "Ready to scan");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.pc.requests() > 0; }));
  bench.run(1000);
}

void scanWithThePc(Bench& bench) {
  bench.pc.nameItem("1234", "Resistor 10k");
  bench.scan("1234");
  waitFor(bench, "Part found");
  for (const char key : std::string("25#D")) bench.press(key);
  bench.press('A');
  waitFor(bench, "Resistor 10k");
  bench.run(5000);
  bench.scan("0042");
  waitFor(bench, "Part not found");
  bench.press('C');
  // The module waits before it reads the same label again.
  bench.run(4000);
  bench.scanAndPress("0042", "3B");
  bench.run(5000);
  bench.scanBag(kDigiKeyBag);
  waitFor(bench, "New part");
  // A bag can only be added.
  bench.press('B');
  bench.press('A');
  bench.run(5000);
  bench.scanAndPress(kTmeLabel, "A");
  bench.run(5000);
  bench.scan("https://example.com");
  waitFor(bench, kScanRejectedCode);
  bench.press('C');

  // The failure of one scan waits while the next amount is typed.
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.failCode = "0007";
    pc.delayBooking = true;
  });
  bench.scanAndPress("0007", "B");
  bench.scan("1234");
  bench.pc.set([](FakePc::Behaviour& pc) { pc.delayBooking = false; });
  bench.run(3000);
  TEST_ASSERT_FALSE(bench.shows("Not enough stock"));
  bench.press('C');
  waitFor(bench, "Not enough stock");
  bench.press('C');
  bench.run(5000);
}

void printLabels(Bench& bench) {
  pressTo(bench, "C1", "Update Inventatory");
  pressTo(bench, "C", "Ready to scan");
  bench.pc.set([](FakePc::Behaviour& pc) {
    pc.quickLabels = {"Resistors", "Capacitors", "Diodes", "Transistors", "Connectors", "Cables"};
    pc.pollsUntilPrinted = 3;
  });
  pressTo(bench, "C1", "Quick labels");
  waitFor(bench, "2  Capacitors");
  pressTo(bench, "D", "Cables");
  pressTo(bench, "1", "Printing label");
  waitFor(bench, "Label sent");
  bench.run(5000);
  // It opens on the page that was used last.
  pressTo(bench, "C1", "Quick labels");
  waitFor(bench, "Cables");
  pressTo(bench, "2", "Printing label");
  pressTo(bench, "C", "Ready to scan");
  pressTo(bench, "C1", "Quick labels");
  waitFor(bench, "Cables");
  pressTo(bench, "D", "2  Capacitors");
  bench.pcRunning(false);
  bench.press('3');
  waitFor(bench, kPrintNoReplyCode);
  bench.press('C');
  pressTo(bench, "C1", "Quick labels");
  bench.wifi(false);
  bench.press('1');
  waitFor(bench, kPresetsNotLoadedCode);
  bench.press('C');
  bench.wifi(true);
  bench.pcRunning(true);
  bench.run(20000);
}

void changeSettings(Bench& bench) {
  pressTo(bench, "C2", "Device settings");
  pressTo(bench, "1", "Display");
  pressTo(bench, "1", "Display contrast\n");
  pressTo(bench, "AAB", "\n44\n");
  pressTo(bench, "C", "Contrast  44");
  pressTo(bench, "2", "Backlight\n");
  bench.press('B');
  bench.press('A');
  pressTo(bench, "C", "Display");
  pressTo(bench, "C", "Device settings");
  pressTo(bench, "2", "Energy");
  pressTo(bench, "2", "Sleep after\n");
  bench.press('A');
  pressTo(bench, "C", "Energy");
  pressTo(bench, "3", "Turn off after\n");
  bench.press('A');
  pressTo(bench, "C", "Energy");
  pressTo(bench, "D1", "Type mAh");
  pressTo(bench, "50A", "Use ");
  bench.press('#');
  bench.press('#');
  pressTo(bench, "1500", "1500 mAh");
  pressTo(bench, "A", "Energy");
  pressTo(bench, "C", "Device settings");
  pressTo(bench, "3", "Pair with new PC?");
  pressTo(bench, "C", "Device settings");
  pressTo(bench, "C", "Ready to scan");
}

void scanWithoutThePc(Bench& bench) {
  bench.pcRunning(false);
  bench.run(5000);
  bench.scanAndPress("1234", "2A");
  bench.wifi(false);
  bench.scanAndPress("0042", "A");
  bench.scanAndPress("0007", "B");
  bench.run(5000);
  bench.scanAndPress(kTmeLabel, "A");
  bench.scanAndPress("1234", "4A");
  bench.wifi(true);
  bench.run(15000);
  bench.pcRunning(true);
  // The failure among them is the only one that needs a look.
  waitFor(bench, "Not enough stock");
  bench.press('C');
  bench.run(20000);
  EXPECT_TEXT("", bench.queue());
}

void skipStuckScan(Bench& bench) {
  bench.pc.set([](FakePc::Behaviour& pc) { pc.refuseWith = 500; });
  bench.scanAndPress("5555", "A");
  waitFor(bench, kSyncBlockedCode);
  pressTo(bench, "#", "PC keeps refusing");
  pressTo(bench, "C", kSyncBlockedCode);
  pressTo(bench, "C#", "PC keeps refusing");
  pressTo(bench, "C3", "Skip stuck scan?");
  pressTo(bench, "C3", "Skip stuck scan?");
  bench.press('A');
  EXPECT_TEXT("", bench.queue());
  bench.pc.set([](FakePc::Behaviour& pc) { pc.refuseWith = 0; });
  bench.run(10000);
}

void sleepAndWake(Bench& bench) {
  bench.hold("D", 2500);
  EXPECT_TEXT("", bench.screen());
  bench.run(kMinute);
  bench.hold("D", 2500);
  waitFor(bench, "Ready to scan");
  bench.run(10000);

  // Into standby while a request has no answer yet, and back before the network has noticed.
  bench.pc.set([](FakePc::Behaviour& pc) { pc.silent = true; });
  bench.scanAndPress("1234", "A");
  bench.hold("D", 2000);
  bench.hold("D", 2000);
  bench.pc.set([](FakePc::Behaviour& pc) { pc.silent = false; });
  bench.run(20000);

  // Energy saving: a key stops the countdown, wakes the scanner, and the timer switches it off.
  pressTo(bench, "C221", "Energy");
  pressTo(bench, "CC", "Ready to scan");
  waitFor(bench, "Going to sleep", 10 * kMinute);
  bench.press('5');
  waitFor(bench, "Ready to scan");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.screen().empty(); }, 10 * kMinute));
  bench.press('5');
  waitFor(bench, "Ready to scan");
  bench.run(10000);
  waitFor(bench, "Turning off", 60 * kMinute);
  bench.press('5');
  bench.run(10000);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.isOn(); }, 60 * kMinute));
  TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);
  bench.run(kMinute);
  bench.press('*');
  bench.run(20000);
  pressTo(bench, "C221", "Energy");
}

void charge(Bench& bench) {
  // Dock mode is the fourth line of the page that is open.
  bench.press('4');
  pressTo(bench, "CC", "Ready to scan");
  bench.charger(true, true);
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.screen().empty(); }, kMinute));
  bench.run(kMinute);
  bench.charger(true, false);
  bench.run(5000);
  bench.charger(false, false);
  waitFor(bench, "Ready to scan");
  bench.run(10000);
  pressTo(bench, "C224", "Energy");
  pressTo(bench, "CC", "Ready to scan");

  bench.cutPower();
  bench.batteryMillivolts(3400);
  bench.charger(true, true);
  bench.powerOnAndConnect();
  bench.charger(false, false);
  waitFor(bench, "Battery low");
  bench.charger(true, true);
  bench.run(5000);
  bench.charger(false, false);
  waitFor(bench, "Battery low");
  TEST_ASSERT_TRUE(bench.runUntil([&] { return !bench.isOn(); }, 2 * kMinute));
  // Too little to start.
  bench.press('*');
  bench.run(10000);
  TEST_ASSERT_FALSE(bench.isOn());
  bench.cutPower();
  bench.batteryMillivolts(4000);
  bench.powerOnAndConnect();
}

void update(Bench& bench) {
  bench.hold("*D", 2000);
  waitFor(bench, kNoUpdateCode, 3 * kMinute);
  bench.press('C');
  bench.pcRunning(false);
  bench.hold("*D", 2000);
  bench.run(5000);
  bench.press('C');
  waitFor(bench, "Ready to scan");
  bench.pcRunning(true);
  bench.run(10000);

  bench.offerUpdate();
  bench.openUpdate();
  bench.press('C');
  waitFor(bench, "Ready to scan");
  bench.scanAndPress("1234", "A");
  bench.run(10000);
  // Asked for in standby, and nobody answers.
  bench.hold("D", 2500);
  bench.openUpdate();
  bench.run(70000);
  waitFor(bench, "Ready to scan");
  // Wi-Fi goes away in the middle of the download.
  bench.openUpdate();
  bench.later(100, [&] { bench.wifi(false); });
  bench.press('A');
  waitFor(bench, kUpdateFailedCode, 3 * kMinute);
  bench.press('C');
  bench.wifi(true);
  bench.run(20000);

  const int boots = bench.boots();
  bench.openUpdate();
  bench.press('A');
  TEST_ASSERT_TRUE(bench.runUntil([&] { return bench.boots() > boots; }));
  bench.run(40000);
  TEST_ASSERT_TRUE(hostFirmwareSlots().slots[1].state == HostFirmwareSlots::State::Valid);
  bench.pc.serveFirmware("", "");
  bench.run(10000);
}

void repairQueue(Bench& bench) {
  bench.pcRunning(false);
  bench.scanAndPress("5555", "A");
  bench.scanAndPress("1234", "6A");
  bench.cutPower();
  auto& records = host_nvs::storage()["outbox/inv_outbox"];
  for (auto& [key, value] : records) {
    if (key != "hdr" && key != "device") {
      value.resize(10);
      break;
    }
  }
  bench.pcRunning(true);
  bench.powerOnAndConnect();
  waitFor(bench, kQueueUnreadableCode);
  pressTo(bench, "#", "Queue cannot be read");
  pressTo(bench, "CC3", "Repair scan queue?");
  pressTo(bench, "C3", "Repair scan queue?");
  bench.press('A');
  waitFor(bench, "Ready to scan");
  bench.run(20000);
  EXPECT_TEXT("", bench.queue());
}

void pairAgain(Bench& bench) {
  bench.hold("#", 2500);
  waitFor(bench, "Pair with new PC?");
  pressTo(bench, "C", "Ready to scan");
  bench.hold("#", 2500);
  bench.press('A');
  waitFor(bench, "Pair this scanner");
  TEST_ASSERT_TRUE(bench.pairFromPc(kToken));
  waitFor(bench, "Ready to scan");
  bench.scanAndPress("1234", "A");
  bench.run(20000);
}

void powerOff(Bench& bench) {
  bench.hold("*", 2000);
  bench.run(1000);
  TEST_ASSERT_TRUE(bench.isOn());
  // Held too long, it stays on.
  bench.hold("*", 15000);
  TEST_ASSERT_TRUE(bench.isOn());
  bench.run(20000);
  bench.pcRunning(false);
  bench.scanAndPress("0042", "9A");
  bench.hold("*", 5000);
  bench.run(8000);
  TEST_ASSERT_TRUE(bench.lastStop() == ChipStop::DeepSleep);
  EXPECT_TEXT("0042:+9", bench.queue());
}

}  // namespace

APP_TEST(test_app_a_whole_day_through_every_screen) {
  Bench bench;
  pairForTheFirstTime(bench);
  scanWithThePc(bench);
  printLabels(bench);
  changeSettings(bench);
  scanWithoutThePc(bench);
  skipStuckScan(bench);
  sleepAndWake(bench);
  charge(bench);
  update(bench);
  repairQueue(bench);
  pairAgain(bench);
  powerOff(bench);
  EXPECT_TEXT("1234:+2 0042:-3 " + kBagCode + ":+50 " + kTmeCode + ":+5 1234:+2 0042:+1 " + kTmeCode +
                  ":+5 1234:+4 1234:+1 1234:+1 1234:+6 1234:+1",
              bench.pc.stock());
}
