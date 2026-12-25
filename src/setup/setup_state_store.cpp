// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Inventatory Scanner R1 persistent provisioning state.

#include "setup/setup_state_store.h"

#include "InventatoryScanSecurity.h"
#include "storage/nvs_retry.h"

namespace inventatory_scan {

namespace {

constexpr char kSetupNamespace[] = "inv_setup";
static_assert(sizeof(kSetupNamespace) <= 16, "NVS namespace exceeds ESP32's 15-character limit");
// The ESP-IDF Wi-Fi driver's namespace in the default NVS partition.
constexpr char kWifiDriverNamespace[] = "nvs.net80211";

}  // namespace

bool SetupStateStore::begin() { return prefs_.begin(kSetupNamespace, false); }

bool SetupStateStore::open(ProvisionedSettings& settings) {
  // After a failed read, only another opening of the partition finds the pairing again.
  for (uint8_t attempt = 0; attempt < 2; ++attempt) {
    prefs_.end();
    if (openWholePartition(NVS_DEFAULT_PART_NAME) && begin() && load(settings)) return true;
  }
  return false;
}

bool SetupStateStore::complete() const {
  return prefs_.getUInt("magic", 0) == kMagic &&
         prefs_.getUShort("version", 0) == kVersion &&
         prefs_.getBool("complete", false);
}

bool SetupStateStore::load(ProvisionedSettings& settings) const {
  settings = {};
  // An open network has an empty password, so a failed read needs a value of its own. No password holds a line break.
  const String unread("\n");
  readSucceeds([&] {
    settings.wifiPassword = prefs_.getString("password", unread);
    return settings.wifiPassword != unread;
  });
  if (settings.wifiPassword == unread) settings.wifiPassword = "";
  return readSucceeds([&] {
    settings.wifiSsid = prefs_.getString("ssid", "");
    settings.deviceToken = prefs_.getString("token", "");
    return complete() && settings.wifiSsid.length() > 0 && isValidTransportToken(settings.deviceToken);
  });
}

bool SetupStateStore::savePending(const ProvisionedSettings& settings) {
  if (settings.wifiSsid.length() == 0 || settings.wifiSsid.length() > 32 ||
      settings.wifiPassword.length() > 63 || !isValidTransportToken(settings.deviceToken)) {
    return false;
  }

  // An earlier failure can have left two copies of a value in flash. Only erasing removes both.
  if (!eraseAll()) return false;
  // putString() returns strlen(value), so an empty password (open network) is accepted.
  return prefs_.putString("ssid", settings.wifiSsid) == settings.wifiSsid.length() &&
         prefs_.putString("password", settings.wifiPassword) == settings.wifiPassword.length() &&
         prefs_.putString("token", settings.deviceToken) == settings.deviceToken.length() &&
         prefs_.putULong64("request_counter", 0) == sizeof(uint64_t) &&
         prefs_.putUInt("magic", kMagic) && prefs_.putUShort("version", kVersion);
}

bool SetupStateStore::commit() {
  const bool staged = readSucceeds([&] {
    return prefs_.getUInt("magic", 0) == kMagic && prefs_.getUShort("version", 0) == kVersion &&
           prefs_.getString("ssid", "").length() > 0 && isValidTransportToken(prefs_.getString("token", ""));
  });
  return staged && prefs_.putBool("complete", true);
}

bool SetupStateStore::save(const ProvisionedSettings& settings) {
  return savePending(settings) && commit();
}

bool SetupStateStore::reserveTransportCounter(uint64_t& counter) {
  if (!complete()) return false;
  if (!counterBlockValid_ || counterNext_ >= counterCeiling_) {
    // The persisted value is the previous block's ceiling; counters at or below it may be sent already.
    // One that is missing or cannot be read must not look like a low number, so it reads as the highest,
    // which the next line refuses.
    const std::uint64_t base = counterBlockValid_ ? counterCeiling_ : prefs_.getULong64("request_counter", UINT64_MAX);
    if (base > UINT64_MAX - kCounterBlock) return false;
    const std::uint64_t ceiling = base + kCounterBlock;
    if (prefs_.putULong64("request_counter", ceiling) != sizeof(ceiling)) return false;
    counterNext_ = base;
    counterCeiling_ = ceiling;
    counterBlockValid_ = true;
  }
  counter = ++counterNext_;
  return true;
}

bool SetupStateStore::eraseAll() {
  counterBlockValid_ = false;
  // Mark it incomplete first: when the power goes or a write fails, what is left must not look like a pairing. A value on
  // a page that NVS gave up cannot be erased, and is back at the next start.
  return flashAnswers(NVS_DEFAULT_PART_NAME) && prefs_.putBool("complete", false) &&
         flashAnswers(NVS_DEFAULT_PART_NAME) && prefs_.clear();
}

bool SetupStateStore::clear() {
  const bool cleared = eraseAll();
  // Best effort: the record above decides whether pairing was cleared.
  clearWifiDriverCopy();
  return cleared;
}

bool SetupStateStore::clearWifiDriverCopy() {
  Preferences driver;
  if (!flashAnswers(NVS_DEFAULT_PART_NAME) || !driver.begin(kWifiDriverNamespace, false)) return false;
  const bool cleared = driver.clear();
  driver.end();
  return cleared;
}

}  // namespace inventatory_scan
