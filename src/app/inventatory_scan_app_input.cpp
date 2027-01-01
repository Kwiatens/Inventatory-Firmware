// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "app/inventatory_scan_app.h"

#include "InventatoryScanCore.h"
#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanUiPolicy.h"
#include "config/config.h"
#include "config/version.h"
#include "log/device_log.h"
#include "ota/firmware_validity.h"

#include <cctype>

namespace inventatory_scan {

namespace {

// Longer than the module's pause for the same label (zone 0x0013) with one read interval (0x0005).
constexpr unsigned long kLabelInViewMs = 3000UL;

bool isQuantityCode(const String& code) {
  const auto trimmed = trimCopy(code);
  if (trimmed.length() == 0) {
    return false;
  }
  for (size_t index = 0; index < trimmed.length(); ++index) {
    if (!std::isdigit(static_cast<unsigned char>(trimmed[index]))) {
      return false;
    }
  }
  return true;
}

bool hasAimPrefix(const String& value, char symbology) {
  return value.length() >= 2U && value[0] == ']' &&
         std::tolower(static_cast<unsigned char>(value[1])) == std::tolower(static_cast<unsigned char>(symbology));
}

bool hasIso15434Macro06Envelope(const String& value) {
  if (!value.startsWith("[)>")) {
    return false;
  }

  if (value.length() >= 6U && static_cast<unsigned char>(value[3]) == 0x1EU && value[4] == '0' && value[5] == '6') {
    return true;
  }

  // Some profiles strip RS/GS, so Macro 06 can arrive as "[)>06P..." without them.
  return value.length() >= 5U && value[3] == '0' && value[4] == '6';
}

bool isDataMatrixScan(const String& value) {
  return hasAimPrefix(value, 'd') || hasIso15434Macro06Envelope(stripAimSymbologyPrefix(value));
}

bool isQrScan(const String& value) {
  return hasAimPrefix(value, 'q');
}

// Short presses wake a device asleep on its energy saving timer and dismiss a countdown warning.
// Holds keep their meaning: '*' warns and powers off, D toggles standby,
// '*' with D starts an update.
bool isShortKeyPress(InventatoryKeyEventType type) {
  return type == InventatoryKeyEventType::Digit || type == InventatoryKeyEventType::Add ||
         type == InventatoryKeyEventType::Subtract || type == InventatoryKeyEventType::Cancel ||
         type == InventatoryKeyEventType::CycleCursor || type == InventatoryKeyEventType::DeleteDigit;
}


}  // namespace

void InventatoryScanApp::pollScanner() {
  String code;
  if (scanner_.poll(code)) handleScan(code);
}

void InventatoryScanApp::handleScan(const String& code) {
  if (lowBatteryWarning_) {
    deviceLog.println("Scan ignored while the battery warning is shown.");
    return;
  }
  noteUserActivity();
  // A scan dismisses a countdown warning, then is handled as usual.
  dismissEnergyWarning();
  const bool standby = powerMode_ == PowerMode::Standby;
  const bool asksForConfirmation = state_ == State::ConfirmReprovision || state_ == State::ConfirmDiscard ||
                                   state_ == State::ConfirmRepair;
  const bool printing = state_ == State::PrintingLabel;
  if (!scanMayInterruptUi(setupMode_, standby, updating(), asksForConfirmation, printing)) {
    deviceLog.println("Scan ignored while the current operation blocks scanning.");
    return;
  }
  // Reset pending state only once a scan is accepted, so a rejected frame cannot desync the screen.
  // Some GM65 profiles prepend an AIM identifier (]C1, ]Q3 QR, ]d2 Data Matrix). It selects
  // the Data Matrix decoder and the QR path.
  const auto raw = trimCopy(code);
  const auto trimmed = trimCopy(stripAimSymbologyPrefix(raw));
  if (trimmed.length() == 0) {
    return;
  }
  // The module reads a label again every 2 s while it stays in view, and that must not undo the typed amount.
  // After a longer gap somebody scanned it again on purpose, to start over.
  const bool sameLabel = trimmed == openLabel_;
  const bool readJustNow = millis() - openLabelReadAt_ < kLabelInViewMs;
  if (state_ == State::AwaitQuantity && sameLabel && readJustNow) {
    openLabelReadAt_ = millis();
    deviceLog.println("Ignored the label whose amount is open.");
    return;
  }

  ScannedLabel label;
  if (!readLabel(raw, trimmed, label)) return;
  resetPending();
  scan_ = label;
  quantity_.setDefaultValue(label.quantity);
  sync_.startLookup(label.lookupCode);
  setAwaitingQuantity(trimmed);
  display_.showQuantity("Checking inventory", String(label.vendorBag ? "Part " : "Code ") + label.code,
                        quantity_.displayText(), quantity_.cursor(), label.vendorBag, QuantityLookupState::Pending);
  if (!label.vendorBag) {
    deviceLog.println("Enter quantity, then press A to add or B to subtract. C cancels.");
    return;
  }
  deviceLog.print("Decoded default quantity: ");
  deviceLog.println(quantity_.displayText().c_str());
  deviceLog.println("Enter quantity, then press A to add. C cancels.");
}

bool InventatoryScanApp::readLabel(const String& raw, const String& trimmed, ScannedLabel& label) {
  if (isDataMatrixScan(raw)) return readVendorBag(raw, label);
  TmeBagLabel tme;
  if (parseTmeBagLabel(trimmed, tme)) return readTmeBag(tme, label);
  if (!isQrScan(raw) && !isQuantityCode(trimmed)) {
    refuseUnknownLabel("Rejected unrecognized scanner data.");
    return false;
  }
  if (!isStandardMachineCode(trimmed)) {
    refuseUnknownLabel("Rejected non-standard inventory ID scan.");
    return false;
  }
  label.code = trimmed;
  label.lookupCode = trimmed;
  return true;
}

bool InventatoryScanApp::readVendorBag(const String& raw, ScannedLabel& label) {
  DecodedComponentFields decoded;
  if (!decodeComponentDataMatrix(raw, decoded)) {
    refuseUnknownLabel("Rejected non-standard Data Matrix scan.");
    return false;
  }
  // The desktop recognises a DigiKey bag by its -ND part number and a Mouser bag by its line and invoice fields.
  label.eventCode = digiKeyBagCodeForSync(decoded.auxiliaryPartNumber, decoded.manufacturerPartNumber,
                                          kMaximumBagEventCodeBytes);
  const bool mouserBag = label.eventCode.length() == 0 && decoded.customerLine.length() > 0;
  if (mouserBag) label.eventCode = mouserBagCodeForSync(decoded, kMaximumBagEventCodeBytes);
  if (label.eventCode.length() == 0) {
    showScanRefusal("Not a supported vendor bag. Add the part by hand",
                    "Rejected Data Matrix scan that no supported vendor bag carries.");
    return false;
  }
  label.vendorBag = true;
  label.manufacturer = decoded.manufacturer;
  label.manufacturerPartNumber = decoded.manufacturerPartNumber;
  label.partName = decoded.encodedPartName;
  label.quantity = decoded.quantity;
  // Look up by DigiKey part number, or a Mouser bag's P field, which the desktop matches as the part's SKU;
  // manufacturer number is display only.
  label.lookupCode = trimCopy(decoded.auxiliaryPartNumber);
  if (mouserBag) {
    label.code = label.lookupCode;
  } else if (decoded.manufacturerPartNumber.length() > 0) {
    label.code = decoded.manufacturerPartNumber;
  } else {
    label.code = decoded.encodedPartName;
  }
  if (label.code.length() == 0) label.code = label.lookupCode;
  return true;
}

bool InventatoryScanApp::readTmeBag(const TmeBagLabel& tme, ScannedLabel& label) {
  label.eventCode = tmeBagCodeForSync(tme, kMaximumBagEventCodeBytes);
  if (label.eventCode.length() == 0) {
    showScanRefusal("Label too long to send. Add the part by hand", "Rejected TME label scan that is too long.");
    return false;
  }
  label.vendorBag = true;
  label.code = tme.manufacturerPartNumber;
  label.quantity = tme.quantity;
  // The desktop matches lookups on SKU, which a TME label fills with its TME symbol. The
  // manufacturer part number is not searched, so it would never find the part.
  label.lookupCode = tme.symbol;
  return true;
}

void InventatoryScanApp::refuseUnknownLabel(const char* logMessage) {
  showScanRefusal("Scan not recognised. Add the part by hand", logMessage);
}

SyncResult InventatoryScanApp::localFailure(const char* id, const char* code, const char* message) {
  SyncResult result;
  result.resultId = id;
  result.eventId = id;
  result.status = "failed";
  result.code = code;
  result.message = message;
  return result;
}

void InventatoryScanApp::openMenu() {
  state_ = State::Menu;
  display_.showMenu(sync_.oldestRefused(), outbox_.unreadable());
}

void InventatoryScanApp::returnToReady() {
  state_ = State::Idle;
  display_.showReady();
}

void InventatoryScanApp::handleKey(const InventatoryKeyEvent& event) {
  noteUserActivity();
  // Low-battery warning: only the power-off hold is honoured.
  if (lowBatteryWarning_ && event.type != InventatoryKeyEventType::PowerOff) return;
  // A key press dismisses a countdown warning. Short presses, D holds and # holds are used up;
  // '*' and the update gesture still act.
  if (energyWarningShown()) {
    const bool used = isShortKeyPress(event.type) || event.type == InventatoryKeyEventType::PowerToggle ||
                      event.type == InventatoryKeyEventType::ProvisioningReset;
    dismissEnergyWarning();
    if (used) return;
  }
  // A short press wakes a device asleep on its energy saving timer, and does nothing else.
  if (energyPhase_ == EnergyPhase::Asleep && powerMode_ == PowerMode::Standby && isShortKeyPress(event.type)) {
    deviceLog.println("Woke from energy saving sleep.");
    exitStandby();
    return;
  }
  if (handleHold(event)) return;
  if (setupMode_) {
    // A key press is the physical confirmation that re-opens BLE pairing after a lockout.
    if (provisioning_.locked() && event.type == InventatoryKeyEventType::Add) provisioning_.rearm();
    return;
  }
  if (otaPhase_ == OtaPhase::AwaitConsent) {
    if (event.type == InventatoryKeyEventType::Add) {
      acceptOtaUpdate();
    } else if (event.type == InventatoryKeyEventType::Cancel) {
      declineOtaUpdate("Update declined.");
    }
    return;
  }
  if (updating() && event.type == InventatoryKeyEventType::Cancel) {
    abandonOtaWait("OTA wait cancelled.", false);
    return;
  }
  if (event.type == InventatoryKeyEventType::OtaUpdate) {
    requestOtaUpdate();
    return;
  }
  if (event.type == InventatoryKeyEventType::PowerToggle) {
    toggleStandby();
    return;
  }
  handleShortKey(event);
}

// Returns true if it was a # or * hold, even if the hold did nothing.
bool InventatoryScanApp::handleHold(const InventatoryKeyEvent& event) {
  switch (event.type) {
    case InventatoryKeyEventType::ProvisioningReset:
      // Holding # only opens the confirmation screen; the wipe itself needs A.
      if (setupMode_ || state_ != State::Idle || powerMode_ == PowerMode::Standby || updating()) return true;
      state_ = State::ConfirmReprovision;
      reprovisionFromHold_ = true;
      display_.showResetConfirm();
      return true;
    // The power-off hold also works in setup: deep sleep ends BLE pairing.
    // One second opens the countdown; release, D or # cancels it; four seconds powers off.
    case InventatoryKeyEventType::PowerOffWarning:
      if (state_ == State::Idle && !updating()) startPowerOffWarning();
      return true;
    case InventatoryKeyEventType::PowerOffCancel:
      cancelPowerOffWarning();
      return true;
    case InventatoryKeyEventType::PowerOff:
      if (state_ == State::Idle && !updating()) {
        enterPowerOff();
      } else {
        cancelPowerOffWarning();
      }
      return true;
    default:
      return false;
  }
}

void InventatoryScanApp::toggleStandby() {
  if (state_ != State::Idle) return;
  if (powerMode_ == PowerMode::Standby) {
    exitStandby();
  } else if (!updating()) {
    // Standby turns Wi-Fi off, and the update needs it.
    enterStandby();
  }
}

void InventatoryScanApp::handleShortKey(const InventatoryKeyEvent& event) {
  switch (event.type) {
    case InventatoryKeyEventType::Digit:
      handleDigit(event.value);
      break;
    case InventatoryKeyEventType::CycleCursor:
      handleDKey();
      break;
    case InventatoryKeyEventType::DeleteDigit:
      handleHashKey();
      break;
    case InventatoryKeyEventType::Cancel:
      handleCancel();
      break;
    case InventatoryKeyEventType::Add:
    case InventatoryKeyEventType::Subtract:
      handleAddSubtract(event.type == InventatoryKeyEventType::Add);
      break;
    default:
      break;
  }
}

void InventatoryScanApp::handleDKey() {
  if (state_ == State::QuickLabels && sync_.quickLabels().count > kQuickLabelsPerPage) {
    ++quickLabelPage_;
    showQuickLabels();
  } else if (state_ == State::EnergySaving) {
    cycleEnergyPage();
  } else if (state_ == State::AwaitQuantity) {
    quantity_.cycleCursor();
    display_.updateQuantity(quantity_.displayText(), quantity_.cursor());
  } else if (state_ == State::Idle && powerMode_ == PowerMode::Normal && !display_.errorVisible() &&
             display_.updateAvailableShown()) {
    // D on the Ready screen opens the update the desktop offers; A on the next screen installs it.
    requestOtaUpdate();
  }
}

void InventatoryScanApp::handleHashKey() {
  if (state_ == State::AwaitQuantity) {
    quantity_.deleteDigit();
    display_.updateQuantity(quantity_.displayText(), quantity_.cursor());
    deviceLog.print("Quantity: ");
    deviceLog.println(quantity_.displayText().c_str());
  } else if (state_ == State::AwaitBatteryCapacity) {
    deleteBatteryCapacityDigit();
  } else if (state_ == State::Idle && display_.showFailureHelp()) {
    faultDetailReturn_ = State::Idle;
    state_ = State::FaultDetail;
  } else if ((state_ == State::Idle || state_ == State::Menu) && display_.hasProblem() && !display_.errorVisible()) {
    // Short #: explain the problem on show, from the main screen or the menu.
    faultDetailReturn_ = state_;
    state_ = State::FaultDetail;
    display_.showFaultDetail();
  }
}

void InventatoryScanApp::handleDigit(char digit) {
  switch (state_) {
    case State::Menu:
      if (digit == '1') {
        openQuickLabels();
      } else if (digit == '2') {
        openQuickSettings();
      } else if (digit == '3' && outbox_.unreadable()) {
        state_ = State::ConfirmRepair;
        display_.showRepairConfirm(outbox_.incompatible());
      } else if (digit == '3' && sync_.oldestRefused()) {
        openDiscardQuestion();
      }
      return;
    case State::QuickLabels: {
      const uint8_t selected = static_cast<uint8_t>(digit - '0');
      if (selected >= 1 && selected <= kQuickLabelsPerPage) {
        requestQuickLabelPrint(static_cast<uint8_t>(quickLabelPage_ * kQuickLabelsPerPage + selected));
      }
      return;
    }
    case State::QuickSettings:
      if (digit == '1') {
        openDisplaySettings();
      } else if (digit == '2') {
        energyPage_ = 0;
        openEnergySaving();
      } else if (digit == '3') {
        state_ = State::ConfirmReprovision;
        reprovisionFromHold_ = false;
        display_.showResetConfirm();
      } else if (digit == '4') {
        state_ = State::Idle;
        requestOtaUpdate();
      }
      return;
    case State::DisplaySettings:
      if (digit == '1') {
        state_ = State::AdjustContrast;
        display_.showContrast(lcdContrast_);
      } else if (digit == '2') {
        openBacklightSettings();
      }
      return;
    case State::EnergySaving:
      // Page 1/2 holds the switch, the delays and dock mode; page 2/2 holds the battery capacity.
      if (energyPage_ == 0) {
        if (digit == '1') {
          toggleEnergySaving();
        } else if (digit == '2') {
          openSleepAfterSettings();
        } else if (digit == '3') {
          openPowerOffSettings();
        } else if (digit == '4') {
          toggleDockMode();
        }
      } else if (digit == '1') {
        openBatteryCapacityEntry();
      }
      return;
    case State::AwaitBatteryCapacity:
      appendBatteryCapacityDigit(digit);
      return;
    case State::Idle:
      deviceLog.println("Digit ignored, scan a code first.");
      return;
    case State::AwaitQuantity:
      quantity_.appendDigit(digit);
      display_.updateQuantity(quantity_.displayText(), quantity_.cursor());
      deviceLog.print("Quantity: ");
      deviceLog.println(quantity_.displayText().c_str());
      return;
    default:
      // Other screens take no digits and must not fall into quantity entry.
      return;
  }
}

// C goes back one level, or cancels what is open.
void InventatoryScanApp::handleCancel() {
  switch (state_) {
    case State::Idle:
      if (display_.errorVisible()) {
        display_.dismissError();
      } else {
        deviceLog.println("Opening device menu.");
        openMenu();
      }
      return;
    case State::ConfirmDiscard:
    case State::ConfirmRepair:
      openMenu();
      return;
    case State::FaultDetail:
      // Return to the screen the fault details were opened from.
      if (faultDetailReturn_ == State::Menu) {
        openMenu();
      } else {
        returnToReady();
      }
      return;
    case State::Menu:
    case State::QuickLabels:
    case State::QuickSettings:
    case State::PrintingLabel:
      sync_.cancelPrint();
      returnToReady();
      return;
    case State::AdjustContrast:
      persistContrast();
      openDisplaySettings();
      return;
    case State::AdjustBacklight:
      // Each change is already saved; C only leaves the picker.
      openDisplaySettings();
      return;
    case State::AdjustSleepAfter:
    case State::AdjustPowerOff:
    case State::AwaitBatteryCapacity:
      openEnergySaving();
      return;
    case State::EnergySaving:
    case State::DisplaySettings:
      openQuickSettings();
      return;
    case State::ConfirmReprovision:
      if (reprovisionFromHold_) {
        reprovisionFromHold_ = false;
        returnToReady();
      } else {
        openQuickSettings();
      }
      return;
    default:
      resetPending();
      display_.finishInteraction();
      deviceLog.println("Cancelled pending scan.");
      return;
  }
}

// A and B: step a setting, confirm a dialog (A only), or submit the quantity.
void InventatoryScanApp::handleAddSubtract(bool add) {
  switch (state_) {
    case State::AdjustContrast:
      if (add && lcdContrast_ > 0) --lcdContrast_;
      if (!add && lcdContrast_ < 63) ++lcdContrast_;
      display_.setContrast(lcdContrast_);
      persistContrast();
      display_.showContrast(lcdContrast_);
      return;
    // A moves towards the first option (Off, or the shortest delay), B towards the last.
    case State::AdjustBacklight: stepBacklightMode(add ? -1 : 1); return;
    case State::AdjustSleepAfter: stepSleepDelay(add ? -1 : 1); return;
    case State::AdjustPowerOff: stepPowerOffDelay(add ? -1 : 1); return;
    case State::AwaitBatteryCapacity:
      if (add) confirmBatteryCapacity();
      return;
    case State::ConfirmReprovision:
      if (add) confirmReprovision();
      return;
    case State::ConfirmRepair:
      if (add) confirmRepair();
      return;
    case State::ConfirmDiscard:
      if (add) confirmDiscard();
      return;
    case State::AwaitQuantity:
      break;
    default:
      deviceLog.println("No scanned code to submit.");
      return;
  }
  if (scan_.code.length() == 0) {
    deviceLog.println("No scanned code to submit.");
    return;
  }
  if (scan_.vendorBag && !add) {
    deviceLog.println("Component scans use A to confirm the quantity.");
    return;
  }
  submitCurrent(add);
}

void InventatoryScanApp::confirmReprovision() {
  // The longest request: 6 s to find the PC, 1.5 s to connect and 4 s for the answer.
  const bool paused = link_.pauseAndWait(12000UL);
  const bool erased = paused && setupStore_.clear();
  if (!erased) display_.showLocalFailure(localFailure("local-reset", kPairingClearFailedCode, "Could not clear pairing"));
  if (!paused) {
    state_ = State::Idle;
    return;
  }
  if (erased) {
    deviceLog.println("Re-pair requested from quick settings; restarting BLE setup.");
  } else {
    // A part of it can be gone. Only a start opens "nvs" again, and then the scanner is paired or asks for a pairing.
    deviceLog.println("The pairing could not be erased; restarting.");
    display_.tick();
    delay(2000);
  }
  confirmRunningFirmware("restarted for re-pairing");
  ESP.restart();
}

void InventatoryScanApp::confirmRepair() {
  std::size_t salvaged = 0;
  std::size_t dropped = 0;
  const auto result = outbox_.repair(salvaged, dropped);
  if (result == OutboxStore::RepairResult::Repaired) {
    deviceLog.println("Scan queue repaired.");
    display_.setQueueUnreadable(false);
    returnToReady();
  } else if (result == OutboxStore::RepairResult::StorageFailed) {
    display_.showLocalFailure(localFailure("local-queue", kRepairFailedCode, "Could not repair queue"));
    state_ = State::Idle;
  } else {
    returnToReady();
  }
}

void InventatoryScanApp::openDiscardQuestion() {
  DeviceEventRecord oldest;
  outbox_.peek(0, oldest);
  discardEventId_ = oldest.eventId;
  state_ = State::ConfirmDiscard;
  display_.showDiscardConfirm();
}

void InventatoryScanApp::confirmDiscard() {
  DeviceEventRecord oldest;
  const bool readable = outbox_.peek(0, oldest);
  // Syncing goes on while the question is open. Once the PC has taken the scan, another one is the oldest,
  // and nobody agreed to delete that.
  if (outbox_.empty() || (readable && oldest.eventId != discardEventId_)) {
    returnToReady();
  } else if (readable && sync_.discardOldest()) {
    display_.noteDiscarded();
    deviceLog.println("Discarded the oldest queued scan at the operator request.");
    returnToReady();
  } else {
    display_.showLocalFailure(localFailure("local-queue", kDiscardFailedCode, "Could not discard scan"));
    state_ = State::Idle;
  }
}

void InventatoryScanApp::submitCurrent(bool add) {
  const ScannedLabel label = scan_;
  const auto delta = quantity_.consume(add);
  bool queued = false;
  if (label.vendorBag) {
    queued = queueEvent(DeviceEventKind::InventoryReceive, label.eventCode, delta, label.manufacturer,
                        label.manufacturerPartNumber, label.partName);
  } else {
    queued = queueEvent(DeviceEventKind::InventoryAdjust, label.code, delta);
  }
  resetPending();
  if (!queued) return;  // The failure screen is already showing.
  String item = String("Code ") + label.code;
  if (label.vendorBag) {
    item = label.partName.length() > 0 ? label.partName : label.code;
    deviceLog.print("Queued decoded-component quantity ");
    deviceLog.println(String(delta).c_str());
  }
  if (label.foundName.length() > 0) item = label.foundName;
  returnToReady();
  display_.noteStored(item, delta);
}

// A label that can't be used. The log says why, and the screen too, unless an amount is open:
// a bag can carry a second code next to the one that was scanned.
void InventatoryScanApp::showScanRefusal(const char* screenMessage, const char* logMessage) {
  deviceLog.println(logMessage);
  if (state_ == State::AwaitQuantity) return;
  resetPending();
  display_.showLocalFailure(localFailure("scan-refused", kScanRejectedCode, screenMessage));
}

bool InventatoryScanApp::queueEvent(DeviceEventKind kind, const String& code, int value,
                                    const String& manufacturer, const String& manufacturerPartNumber,
                                    const String& encodedPartName) {
  const auto queueResult =
      outbox_.enqueue(kind, code, value, nullptr, manufacturer, manufacturerPartNumber, encodedPartName);
  if (queueResult != OutboxStore::EnqueueResult::Queued) {
    const bool full = queueResult == OutboxStore::EnqueueResult::QueueFull;
    const bool storage = queueResult == OutboxStore::EnqueueResult::StorageFailed;
    const auto result = localFailure("local-queue", full ? kQueueFullCode : storage ? kScanNotSavedCode : kScanRejectedCode,
                                     full      ? "Sync PC before scanning"
                                     : storage ? "Scan storage write failed"
                                               : "Scan data cannot be saved");
    display_.showLocalFailure(result);
    deviceLog.println(result.message.c_str());
    return false;
  }
  deviceLog.println("Queued protocol v1 inventory event.");
  sync_.sendSoon();
  return true;
}

void InventatoryScanApp::setAwaitingQuantity(const String& labelText) {
  openLabel_ = labelText;
  openLabelReadAt_ = millis();
  state_ = State::AwaitQuantity;
}

void InventatoryScanApp::resetPending() {
  scan_ = {};
  quantity_.clear();
  sync_.endLookup();
  sync_.cancelPrint();
  state_ = State::Idle;
}

}  // namespace inventatory_scan
