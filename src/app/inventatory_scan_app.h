// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "InventatoryScanBattery.h"
#include "InventatoryScanCore.h"
#include "InventatoryScanFirmwarePackage.h"
#include "InventatoryScanUiPolicy.h"
#include "display/backlight.h"
#include "display/display_controller.h"
#include "gm65/gm65_scanner.h"
#include "keypad/keypad.h"
#include "net/pc_link.h"
#include "net/pc_sync.h"
#include "power/battery_monitor.h"
#include "InventatoryScanOutbox.h"
#include "storage/outbox_store.h"
#include "storage/battery_state_store.h"
#include "storage/device_settings_store.h"
#include "setup/ble_provisioning.h"
#include "setup/setup_state_store.h"

namespace inventatory_scan {

class InventatoryScanApp {
 public:
  void begin();
  void loop();
  // False when neither the network nor pairing could start. Only the keys work then, and a new version does not stay.
  bool working() const { return !setupMode_ || provisioning_.active(); }
  // No rollback can follow any more, so what older firmware left behind can go.
  void firmwareConfirmed() { outbox_.eraseOldQueue(); }

 private:
  enum class State : uint8_t {
    Idle,
    AwaitQuantity,
    Menu,
    FaultDetail,
    QuickLabels,
    QuickSettings,
    DisplaySettings,
    AdjustContrast,
    AdjustBacklight,
    EnergySaving,
    AdjustSleepAfter,
    AdjustPowerOff,
    AwaitBatteryCapacity,
    ConfirmReprovision,
    ConfirmDiscard,
    ConfirmRepair,
    PrintingLabel,
  };

  enum class PowerMode : uint8_t {
    Normal,
    Standby,
  };

  // What a scanned label says.
  struct ScannedLabel {
    // From DigiKey, Mouser or TME. Otherwise it's an Inventatory label.
    bool vendorBag = false;
    // The number on the label. For a vendor bag without a part number it's the name on it, or the shop's number.
    String code;
    // What the PC gets instead of the code when it's a vendor bag.
    String eventCode;
    String manufacturer;
    String manufacturerPartNumber;
    String partName;
    int quantity = 1;
    // What the PC searches for to find the name of the part.
    String lookupCode;
    // That name, once the PC has answered. It's for the screen and never sent.
    String foundName;
  };

  // The steps of begin(), in this order.
  void loadDeviceSettings();
  // Switches off again if the battery is too empty.
  void startBattery();
  void holdSplash(unsigned long shownAt);
  void openQueue();
  void handleScan(const String& code);
  bool readLabel(const String& raw, const String& trimmed, ScannedLabel& label);
  bool readVendorBag(const String& raw, ScannedLabel& label);
  bool readTmeBag(const TmeBagLabel& tme, ScannedLabel& label);
  void pollScanner();
  void showScanRefusal(const char* screenMessage, const char* logMessage);
  void refuseUnknownLabel(const char* logMessage);
  bool queueEvent(DeviceEventKind kind, const String& code, int value,
                  const String& manufacturer = String(), const String& manufacturerPartNumber = String(),
                  const String& encodedPartName = String());
  void handleKey(const InventatoryKeyEvent& event);
  bool handleHold(const InventatoryKeyEvent& event);
  void toggleStandby();
  void handleShortKey(const InventatoryKeyEvent& event);
  void handleDKey();
  void handleHashKey();
  void handleDigit(char digit);
  void handleCancel();
  void handleAddSubtract(bool add);
  void confirmReprovision();
  void confirmRepair();
  void openDiscardQuestion();
  void confirmDiscard();
  void openMenu();
  void returnToReady();
  // A failed result for a problem on the device itself, shown without waiting for the PC.
  static SyncResult localFailure(const char* id, const char* code, const char* message);
  void requestOtaUpdate();
  // The desktop's sync response says whether it offers an update; the Ready screen shows it.
  void noteFirmwareOffer(bool offered);
  // What the last answer of the PC changed.
  bool showNews();
  void showPrintNews(const PcSync::News& news);
  void showScanResult(const SyncResult& result);
  // From the request until the update ended or failed. Most keys, warnings and sleep wait for it.
  bool updating() const { return otaPhase_ != OtaPhase::Idle; }
  bool serviceOta();
  void fetchOtaOffer();
  void acceptOtaUpdate();
  void declineOtaUpdate(const char* reason);
  void installOtaUpdate();
  void sendOtaStatus(const char* state, const char* error, const char* reason);
  void failOtaUpdate(FirmwareCheck check);
  void finishOtaQuietly();
  void recoverFromOtaFailure();
  void abandonOtaWait(const char* reason, bool showFailure);
  void enterStandby();
  void exitStandby();
  void enterPowerOff();
  void noteUserActivity();
  void serviceBattery();
  void serviceChargerInput(unsigned long now);
  void onPlugged(unsigned long now);
  void onUnplugged();
  void serviceDockPowerOff(unsigned long now);
  void saveBatteryStateIfDue(unsigned long now);
  bool saveBatteryState();
  uint32_t batteryLoadMilliamps() const;
  // Marks the power-off time in RTC memory; the next boot reads how long the device was off, once.
  static void markPowerOffTime();
  static uint32_t takeBatteryOffMs();
  void serviceBacklight();
  void serviceEnergySaving();
  void startEnergySleepWarning();
  void enterEnergySleep();
  void startEnergyOffWarning();
  void updateEnergyWarning(unsigned long now);
  void dismissEnergyWarning();
  void powerOffForEnergySaving();
  bool energyWarningShown() const {
    return energyPhase_ == EnergyPhase::SleepWarning || energyPhase_ == EnergyPhase::OffWarning;
  }
  void startLowBatteryWarning();
  void updateLowBatteryWarning(unsigned long now);
  void cancelLowBatteryWarning();
  void powerOffForBattery();
  void powerOffWithNotice(const String& title, const String& detail);
  void startPowerOffWarning();
  void cancelPowerOffWarning();
  String batteryEstimateText() const;
  bool canShowBatteryCard() const;
  void submitCurrent(bool add);
  void updateConnectivityDisplay();
  DisplayConnectivityState connectivityState() const;
  const char* syncMode() const;
  void logState(const char* reason) const;
  void setAwaitingQuantity(const String& labelText);
  void resetPending();
  void openQuickLabels();
  void showQuickLabels();
  void openQuickSettings();
  void openDisplaySettings();
  void openBacklightSettings();
  void stepBacklightMode(int step);
  void persistBacklightMode();
  void openEnergySaving();
  void toggleEnergySaving();
  void persistEnergySaving();
  void toggleDockMode();
  void persistDockMode();
  void openSleepAfterSettings();
  void stepSleepDelay(int step);
  void persistSleepDelay();
  void openPowerOffSettings();
  void stepPowerOffDelay(int step);
  void persistPowerOffDelay();
  void cycleEnergyPage();
  void openBatteryCapacityEntry();
  void refreshBatteryCapacityEntry(bool rejected);
  void appendBatteryCapacityDigit(char digit);
  void deleteBatteryCapacityDigit();
  void confirmBatteryCapacity();
  void persistBatteryCapacity();
  void requestQuickLabelPrint(uint8_t label);
  void persistContrast();
  void serviceProvisioning();
  bool beginNormalRuntime();
  void enterSetupAfterRuntimeFailure();
  void openPairing(const char* status);
  void showPairing(const char* status);
  void showPairingCode();

  Gm65Scanner scanner_;
  OutboxStore outbox_;
  DeviceSettingsStore deviceSettings_;
  SetupStateStore setupStore_;
  BleProvisioning provisioning_;
  DisplayController display_;
  BatteryMonitor battery_;
  BatteryTracker batteryTracker_;
  BatteryStateStore batteryStore_;
  Backlight backlight_;
  BacklightMode backlightMode_ = BacklightMode::On;
  // Off by default. The delays apply only while on.
  bool energySavingOn_ = false;
  // Dock mode: standby shortly after the charger is plugged in, and back on when it is removed.
  // It has its own switch, so it works without energy saving.
  bool dockMode_ = false;
  // Standby from dock mode. Removing the charger ends it.
  bool dockStandby_ = false;
  // Dock-mode standby that is scheduled, and when it is due.
  bool dockPowerOffPending_ = false;
  unsigned long dockPowerOffAt_ = 0;
  SleepDelay sleepDelay_ = SleepDelay::Min5;
  PowerOffDelay powerOffDelay_ = PowerOffDelay::Min30;
  // Energy list page (0 or 1), the battery capacity the estimate counts in (mAh), and the capacity being typed.
  uint8_t energyPage_ = 0;
  uint16_t batteryCapacity_ = kBatteryDefaultCapacityMah;
  uint16_t batteryEntryMah_ = 0;
  EnergyPhase energyPhase_ = EnergyPhase::Awake;
  // Sleep start; the power-off countdown runs from here.
  unsigned long sleepStartedAt_ = 0;
  // Seconds last shown on a warning; redraw only when the count changes.
  int energyShownSeconds_ = -1;
  unsigned long lastBatterySampleAt_ = 0;
  // Last NVS save of the gauge state, and the percent saved.
  unsigned long lastBatterySaveAt_ = 0;
  int batterySavedPercent_ = -1;
  bool batterySampled_ = false;
  // On the charger at the last sample; a change shows the dock card.
  bool lastCharging_ = false;
  bool lastChargeDone_ = false;
  // Charger LED signal (charging), with hysteresis.
  bool chargerLedLit_ = false;
  // Charger plugged in, with hysteresis. Sampled every kChargerSampleIntervalMs.
  bool chargerPlugged_ = false;
  bool lastChargerPlugged_ = false;
  unsigned long lastChargerSampleAt_ = 0;
  // Last serial log line of battery and charger status.
  unsigned long lastBatteryLogAt_ = 0;
  // Soft power-off countdown, from the '*' warning to commit or release.
  bool powerOffWarning_ = false;
  // Latched; clears only when the dock connects.
  bool lowBatteryWarning_ = false;
  unsigned long lowBatteryWarningAt_ = 0;
  int lowBatteryShownSeconds_ = -1;
  // Any key or scan keeps the backlight lit in the Auto modes.
  unsigned long lastUserActivityAt_ = 0;
  PcLink link_{setupStore_};
  PcSync sync_{link_, outbox_};
  QuantityComposer quantity_;
  // The whole text of the label whose amount is open, and when the module last read it.
  String openLabel_;
  unsigned long openLabelReadAt_ = 0;
  ScannedLabel scan_;
  State state_ = State::Idle;
  // The screen the fault details were opened from, so C returns to it.
  State faultDetailReturn_ = State::Idle;
  PowerMode powerMode_ = PowerMode::Normal;
  // Re-pair confirmation opened by holding #; C returns to Ready.
  bool reprovisionFromHold_ = false;
  // An update runs Connecting (Wi-Fi and the desktop's offer), AwaitConsent (A installs, C declines),
  // then Installing.
  enum class OtaPhase : uint8_t { Idle, Connecting, AwaitConsent, Installing };
  OtaPhase otaPhase_ = OtaPhase::Idle;
  // Set once an offer was declined, refused or empty, so the Ready screen stops showing the desktop's
  // offer until a restart. A new request clears it.
  bool otaHintsMuted_ = false;
  // The wait for Wi-Fi and an offer ends on timeout or C; once the download starts it runs to the end.
  unsigned long otaWaitStartedAt_ = 0;
  unsigned long otaLastOfferAttempt_ = 0;
  unsigned long otaConsentShownAt_ = 0;
  // The verified header of the offered package; cleared when the update ends.
  FirmwarePackageHeader otaHeader_;
  // Last percent drawn; redraw only when it changes.
  int otaDisplayedPercent_ = -1;
  bool setupMode_ = false;
  bool setupRestartPending_ = false;
  bool setupWifiConnecting_ = false;
  // SYS-01 is on the screen in place of the pairing code.
  bool pairingCodeHidden_ = false;
  unsigned long pairingCodeHiddenAt_ = 0;
  unsigned long setupWifiStartedAt_ = 0;
  // Set on the first loop() pass. A deliberate power off or restart after it confirms a pending OTA image;
  // a refusal during begin(), such as the low-battery notice, proves nothing and leaves it pending.
  bool loopStarted_ = false;
  uint8_t lcdContrast_ = 45;
  uint8_t quickLabelPage_ = 0;
  // The scan the discard question is about.
  String discardEventId_;
};

}  // namespace inventatory_scan
