// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// One scanner on a bench: the real firmware on fake hardware, a PC next to it, and somebody who scans labels,
// presses keys and reads the screen. A new bench is paired, charged, in Wi-Fi range and switched off.
#pragma once

#include "fake_pc.h"
#include "firmware_image.h"

#include "Preferences.h"
#include "host_board.h"
#include "host_tasks.h"

#include <cstddef>
#include <functional>
#include <list>
#include <optional>
#include <string>
#include <vector>

class Bench {
 public:
  static constexpr char kToken[] = "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff";
  static constexpr char kDeviceId[] = "Inventatory-SCANNER-R1";

  Bench();
  ~Bench();
  Bench(const Bench&) = delete;
  Bench& operator=(const Bench&) = delete;

  // Battery in, or back in after cutPower(). Returns when the firmware runs its loop.
  void powerOn();
  // The same, then waits until the scanner has found the PC, if it is there.
  void powerOnAndConnect();
  // Battery out, in the middle of whatever it does. RTC memory is lost, flash stays.
  void cutPower();
  // The chip resets right now and boots again.
  void reset() { chipStopped(host_tasks::ChipStop::Restart); }
  // Lets time pass. A restart boots the firmware again, as on the chip.
  void run(unsigned long ms);
  // Lets time pass until done() is true, at most this long. True if it became true.
  template <typename Done>
  bool runUntil(Done done, unsigned long limitMs = 60000) {
    for (unsigned long waited = 0; !done(); waited += kStepMs) {
      if (waited >= limitMs) return false;
      run(kStepMs);
    }
    return true;
  }
  // Does something at a later moment, even while the firmware is busy and run() has not returned.
  void later(unsigned long ms, std::function<void()> action);
  void cutPowerLater(unsigned long ms) {
    later(ms, [] { host_tasks::stopChip(host_tasks::ChipStop::PowerCut); });
  }
  bool isOn() const { return image_.loaded(); }
  // Why the chip last stopped, and how often it booted.
  std::optional<host_tasks::ChipStop> lastStop() const { return lastStop_; }
  int boots() const { return boots_; }

  // A label in front of the module, for a moment or for longer. A bag has a Data Matrix, the rest a QR code.
  void scan(const std::string& label) { keepInView(label, HostScannerModule::Label::Qr, 0); }
  void scanBag(const std::string& label) { keepInView(label, HostScannerModule::Label::DataMatrix, 0); }
  void keepInView(const std::string& label, HostScannerModule::Label kind, unsigned long ms);
  // Bytes as they arrive on the wire, for cut and split labels.
  void sendFromModule(const std::string& bytes);
  void press(char key) { hold(std::string(1, key), kShortPressMs); }
  // Holds one key or several together, then lets go.
  void hold(const std::string& keys, unsigned long ms);
  // Holds one key and does something else, afterMs into it.
  void holdAnd(char held, unsigned long ms, unsigned long afterMs, const std::function<void()>& action);
  // Holds one key and presses another one for a moment, afterMs into it.
  void holdAndPress(char held, unsigned long ms, char pressed, unsigned long afterMs);
  // Scan a code and press the keys that follow, such as "5A".
  void scanAndPress(const std::string& label, const std::string& keys);

  // The screen now, and every screen since the last call of forgetScreens().
  bool shows(const std::string& text) const;
  bool everShowed(const std::string& text) const;
  // A stored or booked amount: large digits above the part. The sign is drawn, not written.
  bool everShowedAmount(int amount, const std::string& item) const {
    return everShowed("\n" + std::to_string(amount) + "\n" + item + "\n");
  }
  void forgetScreens();
  std::string screen() const;

  // The scans in flash, as "1234:+1 0042:-5". What the next boot would find.
  std::string queue() const;
  std::size_t queued() const;
  std::vector<std::string> queuedIds() const;

  // Everything the setup record held is gone, as on a scanner fresh from the factory.
  void unpair();
  // What Inventatory does to pair: connects with the code on the screen and sends Wi-Fi and token.
  // False when the scanner did not take the code.
  bool pairFromPc(const std::string& token);

  // The PC offers a signed update, 0.2.0 with an image of 20000 bytes.
  void offerUpdate();
  // Asks for it with '*' and D, and waits for the question.
  void openUpdate();

  // The access point goes away or comes back.
  void wifi(bool up);
  // Inventatory is closed or opened: nothing listens on its port, and mDNS has no answer.
  void pcRunning(bool running);
  void batteryMillivolts(unsigned millivolts);
  void charger(bool plugged, bool charging);

  FakePc pc;

 private:
  static constexpr unsigned long kStepMs = 10;
  static constexpr unsigned long kShortPressMs = 100;

  void boot(bool keepRtcMemory);
  void stop();
  // Runs one step of the firmware; when that stops the chip, does what the hardware does next.
  template <typename Step>
  void step(Step step);
  void chipStopped(host_tasks::ChipStop why);

  FirmwareImage image_;
  // A list, so an action keeps its address while its task runs.
  std::list<std::pair<unsigned long, std::function<void()>>> later_;
  std::optional<host_tasks::ChipStop> lastStop_;
  int boots_ = 0;
};

// The wall clock behind gettimeofday(), in microseconds. It counts through deep sleep.
long long benchClockUs();
