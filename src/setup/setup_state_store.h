// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Inventatory Scanner R1 persistent provisioning state.
#pragma once

#include <Arduino.h>
#include <Preferences.h>
#include <cstdint>

namespace inventatory_scan {

struct ProvisionedSettings {
  String wifiSsid;
  String wifiPassword;
  String deviceToken;
};

// Stores validated data only. Inventory events use their own NVS namespace, so a setup reset
// never destroys the outbox.
class SetupStateStore {
 public:
  bool begin();
  // True when the scanner is paired. Only for the start, while Wi-Fi is off and no other store has "nvs" open.
  bool open(ProvisionedSettings& settings);
  bool load(ProvisionedSettings& settings) const;
  // After a failed write the scanner has to restart before the next try: only that opens "nvs" again.
  bool savePending(const ProvisionedSettings& settings);
  bool commit();
  bool save(const ProvisionedSettings& settings);
  bool reserveTransportCounter(std::uint64_t& counter);
  bool clear();
  bool complete() const;
  // Erases the Wi-Fi driver's own copy of the network settings (SSID, password, PMK) from NVS. The firmware
  // keeps those in this store only; the driver wrote its copy while it was left persistent.
  static bool clearWifiDriverCopy();

 private:
  static constexpr uint32_t kMagic = 0x49534554UL;  // "ISET"
  static constexpr uint16_t kVersion = 1;

  // The PC refuses a request number that it has seen, and NVS can find an old one after a failed write. So every start
  // skips a block, and saves the end of the block that it uses. One block lasts a scanner for more than 60 days.
  static constexpr std::uint64_t kCounterBlock = 1ULL << 20;

  bool startCounter();

  bool eraseAll();

  mutable Preferences prefs_;
  std::uint64_t counterNext_ = 0;     // last counter handed out
  std::uint64_t counterCeiling_ = 0;  // end of the block in use
};

}  // namespace inventatory_scan
