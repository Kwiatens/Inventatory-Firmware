// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "app/inventatory_scan_app.h"

#include "InventatoryScanCore.h"
#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanUiPolicy.h"
#include "config/config.h"
#include "config/hardware.h"
#include "config/version.h"
#include "log/device_log.h"
#include "ota/firmware_validity.h"
#include "storage/queue_partition.h"
#include "power/sleep_pins.h"

namespace inventatory_scan {

namespace {

// Pins the board already drives or reads. The backlight and charger pins must not reuse one.
constexpr int kClaimedPins[] = {
    KEYPAD_COLUMN_1_PIN, KEYPAD_COLUMN_2_PIN, KEYPAD_COLUMN_3_PIN, KEYPAD_COLUMN_4_PIN,
    KEYPAD_ROW_1_PIN,    KEYPAD_ROW_2_PIN,    KEYPAD_ROW_3_PIN,    KEYPAD_ROW_4_PIN,
    BATTERY_ADC_PIN,     GM65_TX_PIN,         GM65_RX_PIN,
    hardware::kLcdClockPin, hardware::kLcdDcPin, hardware::kLcdResetPin, hardware::kLcdCsPin,
    hardware::kLcdDataPin,
};
// Straps, RGB and SCK LEDs, USB, in-package flash and PSRAM (docs/hardware.md).
constexpr bool pinIsReserved(int pin) {
  return pin == 0 || pin == 3 || pin == 45 || pin == 46 || pin == 48 || pin == 19 || pin == 20 ||
         (pin >= 26 && pin <= 37);
}

constexpr bool pinIsClaimed(int pin) {
  for (const int claimed : kClaimedPins) {
    if (claimed == pin) return true;
  }
  return false;
}

static_assert(!pinIsReserved(hardware::kBacklightPin), "kBacklightPin is a strap, LED, USB or flash pin");
static_assert(!pinIsReserved(hardware::kChargingLedPin), "kChargingLedPin is a strap, LED, USB or flash pin");
static_assert(!pinIsClaimed(hardware::kBacklightPin),
              "kBacklightPin is already used by the keypad, scanner, battery or LCD");
static_assert(!pinIsClaimed(hardware::kChargingLedPin),
              "kChargingLedPin is already used by the keypad, scanner, battery or LCD");
static_assert(hardware::kBacklightPin != hardware::kChargingLedPin, "backlight and charging LED share a pin");
static_assert(!pinIsReserved(hardware::kConnectorSensePin), "kConnectorSensePin is a strap, LED, USB or flash pin");
static_assert(!pinIsClaimed(hardware::kConnectorSensePin),
              "kConnectorSensePin is already used by the keypad, scanner, battery or LCD");
static_assert(hardware::kConnectorSensePin != hardware::kBacklightPin, "charger input and backlight share a pin");
static_assert(hardware::kConnectorSensePin != hardware::kChargingLedPin, "charger input and charging LED share a pin");

// NVS namespaces are limited to 15 characters plus the terminator.
constexpr char kOutboxNamespace[] = "inv_outbox";
static_assert(sizeof(kOutboxNamespace) <= 16, "NVS namespace exceeds ESP32's 15-character limit");

// Boot splash hold; the mark blooms in over its first part.
constexpr unsigned long kBootSplashHoldMs = 1200UL;
// Long enough to read the error and write down its number.
constexpr unsigned long kPairingErrorShownMs = 6000UL;

}  // namespace

void InventatoryScanApp::begin() {
  deviceLog.println("Inventatory Scanner R1 booting");
  // A wake from power off leaves the scanner, LCD and backlight pins held; nothing reaches them until released.
  releaseDeepSleepPins();
  scanner_.wake();
  link_.begin(DEVICE_ID);
  ProvisionedSettings pairing;
  const bool paired = setupStore_.open(pairing);
  link_.setPairing(pairing);
  // One that an earlier build left in flash.
  if (!SetupStateStore::clearWifiDriverCopy()) deviceLog.println("Could not erase the Wi-Fi driver's stored settings.");
  display_.begin();
  // Lit for the splash; the configured mode takes over in loop().
  backlight_.begin();
  backlight_.setLit(true);
  lastUserActivityAt_ = millis();
  battery_.begin();
  keypadInit();
  loadDeviceSettings();
  startBattery();
  display_.showSplash();
  const unsigned long splashAt = millis();
  // Both fit into the first step of the splash, which is empty. Then the Wi-Fi joins while the splash goes on. When the
  // network doesn't start here, beginNormalRuntime() tries again.
  openQueue();
  if (paired) link_.start();
  holdSplash(splashAt);
  display_.showBoot({});
  display_.tick();
  if (!paired) {
    openPairing("BLE READY");
    return;
  }
  if (beginNormalRuntime()) return;
  deviceLog.println("Normal runtime initialization failed; returning to BLE setup");
  enterSetupAfterRuntimeFailure();
}

void InventatoryScanApp::loadDeviceSettings() {
  if (!deviceSettings_.begin()) {
    deviceLog.println("Device settings storage unavailable; using default contrast.");
    return;
  }
  lcdContrast_ = deviceSettings_.contrast();
  display_.setContrast(lcdContrast_);
  backlightMode_ = backlightModeFromStored(deviceSettings_.backlightMode());
  energySavingOn_ = deviceSettings_.energySavingEnabled();
  dockMode_ = deviceSettings_.dockModeEnabled();
  sleepDelay_ = sleepDelayFromStored(deviceSettings_.sleepDelay());
  powerOffDelay_ = powerOffDelayFromStored(deviceSettings_.powerOffDelay());
  batteryCapacity_ = batteryCapacityFromStored(deviceSettings_.batteryCapacity());
}

void InventatoryScanApp::startBattery() {
  // Gauge resumes from the state saved at power-off; a first boot uses the voltage. The capacity is set first,
  // because the stored charge is a share of it.
  BatteryGaugeState storedBattery;
  batteryTracker_.setCapacity(batteryCapacityUah(batteryCapacity_));
  // Read before Wi-Fi starts: after a long time off this is the cell's resting voltage, the gauge's best reading.
  const uint32_t offMs = takeBatteryOffMs();
  if (batteryStore_.begin() && batteryStore_.load(storedBattery)) batteryTracker_.restore(storedBattery, offMs);
  const uint32_t bootMillivolts = battery_.readMillivolts();
  if (offMs == kBatteryOffUnknownMs) {
    deviceLog.printf("Battery %lu mV, time off unknown\r\n", static_cast<unsigned long>(bootMillivolts));
  } else {
    deviceLog.printf("Battery %lu mV, off for %lu min\r\n", static_cast<unsigned long>(bootMillivolts),
                     static_cast<unsigned long>(offMs / 60000UL));
  }
  // Charger signals are sampled once here. A level at boot is not an edge, so nothing starts.
  chargerLedLit_ = signalHighNext(false, battery_.chargingLedMillivolts());
  chargerPlugged_ = signalHighNext(false, battery_.connectorMillivolts());
  lastChargerPlugged_ = chargerPlugged_;
  lastChargerSampleAt_ = millis();
  batteryTracker_.update(bootMillivolts, chargerLedLit_, millis(), batteryLoadMilliamps(), chargerPlugged_);
  batterySampled_ = true;
  lastBatterySampleAt_ = millis();
  lastCharging_ = batteryTracker_.docked();
  lastChargeDone_ = batteryTracker_.chargeDone();
  display_.setBatteryStatus(batteryTracker_.percent(), lastCharging_, lastChargeDone_, batteryEstimateText());
  // A low cell that is not charging is refused: show why, then sleep again. The gauge decides, and the voltage
  // counts only at the floor. A charger that is plugged in but not charging does not count as charging.
  const int bootPercent = batteryTracker_.refusePercent();
  deviceLog.printf("Boot battery: estimate %d%%, refusal at %d%%, charger LED %s.\r\n", batteryTracker_.estimatePercent(),
                   bootPercent, chargerLedLit_ ? "lit" : "dark");
  if (bootPercent >= 0 && bootPercent <= kBatteryLowPercent && !chargerLedLit_) {
    powerOffWithNotice(bootPercent <= kBatteryCriticalPercent ? String("Battery empty") : String("Battery low"),
                       String("Charge to power on"));
  }
}

void InventatoryScanApp::holdSplash(unsigned long shownAt) {
  while (millis() - shownAt < kBootSplashHoldMs) {
    display_.tick();
    scanner_.service();
    delay(5);
  }
}

void InventatoryScanApp::openQueue() {
  display_.setQueueCapacity(OutboxStore::kCapacity);
  // A new or erased outbox starts at a random sequence point, so event ids cannot repeat.
  if (!ensureQueuePartition() ||
      !outbox_.begin(kOutboxNamespace, DEVICE_ID, freshOutboxSequenceStart(esp_random()))) {
    // The previous image still has its queue, so an update that cannot store scans must not stay.
    rejectRunningFirmware("the scan queue cannot be opened");
    deviceLog.println("Outbox storage unavailable; scans cannot be queued until NVS recovers.");
    return;
  }
  if (!outbox_.load()) {
    deviceLog.println("The stored scans cannot be read.");
  }
  if (outbox_.deviceId() != link_.deviceId()) {
    deviceLog.println("Queued scans belong to the previous device id; keeping it until they are sent.");
    link_.setDeviceId(outbox_.deviceId());
  }
  deviceLog.printf("Outbox ready: %u queued, %u free NVS entries.\r\n", static_cast<unsigned>(outbox_.size()),
                static_cast<unsigned>(outbox_.freeStorageEntries()));
}

void InventatoryScanApp::loop() {
  loopStarted_ = true;
  deviceLog.serviceOverAir(millis());
  serviceChargerInput(millis());
  serviceBattery();
  serviceEnergySaving();
  serviceBacklight();
  scanner_.service();
  // Fault mark on every screen, setup included, while the scanner is not running.
  display_.setScannerFault(scanner_.failing());
  if (setupMode_) {
    InventatoryKeyEvent event;
    while (keypadPoll(event)) handleKey(event);
    serviceProvisioning();
    display_.tick();
    delay(10);
    return;
  }
  updateConnectivityDisplay();
  display_.tick();
  InventatoryKeyEvent event;
  while (keypadPoll(event)) {
    handleKey(event);
    if (updating()) break;
  }

  if (powerMode_ == PowerMode::Standby) {
    display_.tick();
    delay(20);
    return;
  }

  // Drain UART before Wi-Fi work, which may block briefly.
  pollScanner();

  if (serviceOta()) {
    display_.tick();
    delay(2);
    return;
  }

  // Not both in one pass. With scans in the queue each takes 20 ms, and a quick press of a key falls through.
  if (!showNews()) sync_.sendWhenDue(syncMode(), state_ == State::QuickLabels);
  // Drain bytes received during the HTTP call.
  pollScanner();
  updateConnectivityDisplay();
  display_.tick();
  delay(2);
}

bool InventatoryScanApp::beginNormalRuntime() {
  if (!link_.start()) return false;
  logState("boot");
  updateConnectivityDisplay();
  display_.showReady();
  display_.tick();
  return true;
}

void InventatoryScanApp::enterSetupAfterRuntimeFailure() {
  setupMode_ = true;
  if (!link_.pauseAndWait()) {
    setupRestartPending_ = true;
    display_.showBoot("Network busy");
    display_.tick();
    return;
  }

  setupRestartPending_ = false;
  openPairing("NETWORK ERROR");
  pairingCodeHidden_ = true;
  pairingCodeHiddenAt_ = millis();
}

void InventatoryScanApp::openPairing(const char* status) {
  setupMode_ = true;
  if (!provisioning_.begin(link_.deviceId())) deviceLog.println("BLE provisioning could not start");
  showPairing(status);
  display_.tick();
}

// The code, or why there is none.
void InventatoryScanApp::showPairing(const char* status) {
  if (provisioning_.active()) {
    display_.showSetup(provisioning_.pairingCode(), status);
  } else {
    display_.showBoot("Bluetooth error", kBluetoothStartFailedCode);
  }
}

void InventatoryScanApp::showPairingCode() {
  pairingCodeHidden_ = false;
  showPairing(provisioning_.locked() ? "PAIRING LOCKED" : "BLE READY");
}

void InventatoryScanApp::serviceProvisioning() {
  if (setupRestartPending_) {
    enterSetupAfterRuntimeFailure();
    return;
  }

  provisioning_.service();
  // Nobody can pair without the code, so it replaces the error after a while.
  if (pairingCodeHidden_ && millis() - pairingCodeHiddenAt_ >= kPairingErrorShownMs) {
    showPairingCode();
  }
  // Asked in this order, a code that changes while Wi-Fi joins is still drawn after it.
  if (!setupWifiConnecting_ && provisioning_.takePasskeyChanged()) {
    showPairingCode();
  }

  ProvisionedSettings request;
  if (provisioning_.takeRequest(request)) {
    setupWifiConnecting_ = true;
    setupWifiStartedAt_ = millis();
    link_.tryPairing(request);
    display_.showSetup(provisioning_.pairingCode(), "CONNECTING WIFI");
  }
  if (!setupWifiConnecting_) return;
  if (link_.wifiConnected()) {
    setupWifiConnecting_ = false;
    // Keep the record incomplete until the runtime starts, so a reset during BLE teardown
    // returns to setup rather than booting into an unreachable runtime.
    if (!setupStore_.savePending(link_.pairing())) {
      provisioning_.setResult(false, "SAVE FAILED");
      display_.showSetup(provisioning_.pairingCode(), "SAVE FAILED");
      display_.tick();
      delay(2000);
      ESP.restart();
    }
    deviceLog.println("Provisioning: credentials staged");
    provisioning_.setResult(true, "WIFI OK");
    // Let the desktop client receive the terminal notification before BLE is torn down.
    delay(300);
    provisioning_.end();
    setupMode_ = false;
    scanner_.flushInput();
    if (!beginNormalRuntime() || !setupStore_.commit()) {
      // Bluetooth was released and cannot restart this boot. The setup record is still incomplete,
      // so the restart opens pairing again.
      deviceLog.println("Provisioning: normal runtime did not become ready; restarting into BLE setup");
      display_.showBoot("Network error", kNetworkStartFailedCode);
      display_.tick();
      delay(2000);
      ESP.restart();
    } else {
      deviceLog.println("Provisioning: normal runtime ready");
    }
    return;
  }
  if (millis() - setupWifiStartedAt_ > 20000UL) {
    setupWifiConnecting_ = false;
    link_.leaveWifi();
    provisioning_.setResult(false, "WIFI FAILED");
    display_.showSetup(provisioning_.pairingCode(), "WIFI FAILED");
  }
}

}  // namespace inventatory_scan
