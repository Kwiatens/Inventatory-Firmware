// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "display/display_controller.h"

#include <algorithm>
#include <cstring>

#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanUiPolicy.h"
#include "config/hardware.h"
#include "config/version.h"
#include "display/display_style.h"
#include "display/fault_qr.h"

namespace inventatory_scan {

namespace {

// Rows the list body can show; anything beyond this is never drawn.
constexpr std::size_t kListRowLimit = style::kListMaxRows;
static_assert(kListRowLimit <= sizeof(DisplayModel::listRows) / sizeof(DisplayModel::listRows[0]),
              "list row limit exceeds DisplayModel::listRows capacity");
static_assert(kQuickLabelsPerPage <= kListRowLimit, "a quick-label page must fit the list");

// Appends a row, or drops it (returns false) when the list is full.
bool appendListRow(DisplayModel& model, const String& row) {
  if (model.listRowCount >= kListRowLimit) return false;
  model.listRows[model.listRowCount++] = row;
  return true;
}

}  // namespace

void DisplayController::begin() {
  renderer_.begin();
  dirty_ = true;
}

void DisplayController::markDirty() { dirty_ = true; }

void DisplayController::clearContent() {
  // Cancels any pending result dwell; result setters re-arm it. Battery fields are kept.
  resultUntilMs_ = 0;
  storedItem_.clear();
  model_.otaProgress = false;
  model_.countdownSeconds = -1;
  model_.countdownPercent = 0;
  model_.choiceIndex = 0;
  model_.choiceCount = 0;
  model_.header.clear();
  model_.primary.clear();
  model_.secondary.clear();
  model_.amount.clear();
  model_.titleShowsPc = false;
  model_.tertiary.clear();
  model_.actions.clear();
  model_.pageText.clear();
  model_.quantityPrompt.clear();
  model_.listRowCount = 0;
  model_.errorCode.clear();
  for (auto& row : model_.listRows) row.clear();
}

// Standing problem codes, in screen rotation order.
std::size_t DisplayController::standingProblemCodes(const char* (&codes)[kStandingProblemCount]) const {
  std::size_t count = 0;
  if (model_.scannerFault) codes[count++] = kScannerFaultCode;
  if (queueUnreadable_) codes[count++] = kQueueUnreadableCode;
  if (syncBlocked_) codes[count++] = kSyncBlockedCode;
  if (batteryUnreadable_) codes[count++] = kBatteryUnreadableCode;
  return count;
}

bool DisplayController::hasProblem() const {
  return model_.scannerFault || queueUnreadable_ || syncBlocked_ || batteryUnreadable_;
}

static String signedAmount(int delta) { return (delta > 0 ? String("+") : String()) + String(delta); }

// "SYN-01  part name". The no-break space keeps the gap when the line is wrapped.
static String withLead(const String& lead, const String& text) { return lead + "\xA0 " + text; }

// Names the connection. The scanner cannot tell a PC that is off from one with Inventatory closed.
static const char* connectionTitle(DisplayConnectivityState state) {
  switch (state) {
    case DisplayConnectivityState::Online:
    case DisplayConnectivityState::Syncing: return "PC connected";
    case DisplayConnectivityState::PcSearching: return "PC offline";
    default: return "Wi-Fi offline";
  }
}

void DisplayController::refreshReadyContent() {
  model_.header = connectionTitle(model_.connectivity);
  model_.showPcStatus = false;
  model_.titleShowsPc = true;
  model_.amount.clear();
  model_.bodyKind = DisplayBodyKind::Status;
  model_.rail = DisplayRailStyle::None;
  const char* codes[kStandingProblemCount];
  const std::size_t problems = standingProblemCodes(codes);
  // A standing problem blocks scanning: show its rotating code in place of the ready text.
  if (problems > 0) {
    model_.primary = "There is a problem";
    model_.secondary.clear();
    model_.errorCode = codes[faultRotationIndex(millis(), problems, kFaultRotateMs)];
  } else if (queueSync_.visible()) {
    refreshSyncContent();
  } else {
    model_.errorCode.clear();
    model_.primary = "Ready to scan";
    const std::size_t left = queueSpaceLeft(model_.queueDepth, queueCapacity_);
    if (queueSync_.linked() && (model_.queueDepth || desktopPending_)) {
      model_.primary = "Syncing";
      model_.secondary.clear();
    } else if (left == 0) {
      model_.primary = "Memory full";
      model_.secondary = "Open Inventatory to sync";
    } else if (left <= kQueueSpaceWarning) {
      model_.secondary = "Sync soon, " + String(left) + (left == 1 ? " scan left" : " scans left");
    } else if (updateAvailableShown()) {
      model_.secondary = "Update available";
    } else {
      model_.secondary = "Point at a label";
    }
  }
  // The # key explains a problem, from the main screen and the menu.
  if (problems > 0) {
    model_.actions = "# Fault info C Menu";
  } else if (updateAvailableShown()) {
    model_.actions = "D Update C Menu";
  } else {
    model_.actions = "C Menu";
  }
}

// Catching up with the PC: counts the scans it has confirmed.
void DisplayController::refreshSyncContent() {
  model_.errorCode.clear();
  model_.bodyKind = DisplayBodyKind::Sync;
  model_.secondary.clear();
  const std::size_t done = shownSyncCount();
  model_.primary = queueSync_.synced() && done == queueSync_.total() ? "Synced"
                   : queueSync_.waiting(millis()) ? "Waiting for PC"
                                                  : "Syncing";
  model_.amount = String(done) + "/" + String(queueSync_.total());
}

// The text follows the bar, so both finish together.
std::size_t DisplayController::shownSyncCount() const {
  return queueBarCount(syncConfirmedPx_, queueSync_.done(), queueSync_.total(), style::kSyncFillW);
}

// With a PC the answer brings the amount. Without one, updateQueueView() shows the scan as entered.
void DisplayController::noteStored(const String& item, int delta) {
  storedItem_ = item;
  storedDelta_ = delta;
}

// Follows the sync and the timed labels; rebuilds the Ready screen only when something on it changed.
void DisplayController::updateQueueView(unsigned long now) {
  queueSync_.update(now,
                    model_.connectivity == DisplayConnectivityState::Online ||
                        model_.connectivity == DisplayConnectivityState::Syncing,
                    model_.queueDepth, desktopPending_);
  // Once the PC has answered everything, the saved scan is old news.
  if (queueSync_.linked() && model_.queueDepth == 0 && desktopPending_ == 0) storedItem_.clear();
  if (storedItem_.length() > 0 && !queueSync_.linked() && model_.mode == DisplayUiMode::Ready) {
    const String item = storedItem_;
    clearContent();
    fillAmount(item, storedDelta_);
    markDirty();
  }
  QueueView view;
  view.visible = queueSync_.visible();
  view.syncing = queueSync_.syncing();
  view.waiting = queueSync_.waiting(now);
  if (view.syncing && !queueView_.syncing) syncBarW_ = syncSentPx_ = syncConfirmedPx_ = 0;
  view.done = shownSyncCount();
  view.total = queueSync_.total();
  if (view == queueView_) return;
  queueView_ = view;
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

// Moves the sync bar towards the real counts. A hidden bar has nothing to animate.
void DisplayController::stepSyncBar(unsigned long now) {
  // The bar is full at the number of scans in this sync, so even a few of them visibly move it.
  const bool shown = queueSync_.visible() && model_.mode == DisplayUiMode::Ready;
  const std::size_t total = queueSync_.visible() ? queueSync_.total() : 0;
  const std::size_t here = model_.queueDepth < total ? model_.queueDepth : total;
  const int sent = queueBarPixels(total - here, total, style::kSyncFillW);
  const int confirmed = queueBarPixels(total ? queueSync_.done() : 0, total, style::kSyncFillW);
  if (!shown) {
    syncBarW_ = style::kSyncBarW;
    syncSentPx_ = sent;
    syncConfirmedPx_ = confirmed;
    return;
  }
  if (now - lastBarStepMs_ < kQueueBarStepMs) return;
  lastBarStepMs_ = now;
  const bool closing = queueSync_.closing(now);
  syncBarW_ = constrain(syncBarW_ + (closing ? -style::kSyncBarOpenStep : style::kSyncBarOpenStep), 0, style::kSyncBarW);
  // The bar opens before it fills.
  if (closing || syncBarW_ < style::kSyncBarW) return;
  constexpr int kStep = 3;
  syncSentPx_ = queueBarStep(syncSentPx_, sent, kStep);
  syncConfirmedPx_ = queueBarStep(syncConfirmedPx_, confirmed, kStep);
}

void DisplayController::setUpdateAvailable(bool available) {
  if (updateAvailable_ == available) return;
  updateAvailable_ = available;
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

// Only while the desktop is reachable and nothing more pressing holds the line.
bool DisplayController::updateAvailableShown() const {
  return updateAvailable_ && !hasProblem() && !displayQueueDepth(model_.queueDepth) &&
         model_.connectivity == DisplayConnectivityState::Online;
}

void DisplayController::setSyncBlocked(bool blocked) {
  if (syncBlocked_ == blocked) return;
  syncBlocked_ = blocked;
  model_.problemMark = hasProblem();
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

void DisplayController::setQueueUnreadable(bool unreadable) {
  if (queueUnreadable_ == unreadable) return;
  queueUnreadable_ = unreadable;
  model_.problemMark = hasProblem();
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

void DisplayController::setBatteryUnreadable(bool unreadable) {
  if (batteryUnreadable_ == unreadable) return;
  batteryUnreadable_ = unreadable;
  model_.problemMark = hasProblem();
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

void DisplayController::setConnectivity(DisplayConnectivityState state, std::size_t queueDepth,
                                        uint16_t desktopPending) {
  const bool changed = model_.connectivity != state || model_.queueDepth != queueDepth ||
                       desktopPending_ != desktopPending;
  desktopPending_ = desktopPending;
  model_.connectivity = state;
  model_.queueDepth = queueDepth;
  updateQueueView(millis());
  if (!changed) return;
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

void DisplayController::showSplash() {
  splashShownAt_ = millis();
  clearContent();
  model_.mode = DisplayUiMode::Splash;
  model_.primary = "Inventatory";
  model_.secondary = "Scanner R1";
  model_.tertiary = String("v") + kFirmwareVersion;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  markDirty();
}

// Boot stage replaces the product name until the scanner is ready.
void DisplayController::showBoot(const String& stage, const String& code) {
  showSplash();
  model_.mode = DisplayUiMode::Boot;
  if (stage.length() == 0) return;
  model_.primary = stage;
  model_.secondary = code.length() > 0 ? code : String("See USB serial");
}

// Soft power-off warning: a countdown bar overlay; the screen beneath returns when it clears.
void DisplayController::showPowerWarning() {
  overlay_ = DisplayModel();
  overlay_.mode = DisplayUiMode::PowerWarning;
  overlay_.rail = DisplayRailStyle::None;
  overlay_.primary = "Powering off";
  overlay_.secondary = "Release * to cancel";
  overlayActive_ = true;
  overlayStartedAt_ = millis();
  overlayUntilMs_ = 0;
  markDirty();
}

// Plays the power-off ending to the end: the mark sinks behind the glass, then the panel goes dark.
// The caller sleeps the chip after this returns.
void DisplayController::playPowerOffSink() {
  clearOverlay();
  clearContent();
  model_.mode = DisplayUiMode::PowerOff;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.primary = "Press * to wake";
  for (int step = 0; step < kPowerOffSinkSteps; ++step) {
    renderPowerOffFrame(powerOffSinkOffset(step));
    delay(step < kPowerOffSinkSteps - 1 ? kPowerOffSinkStepMs : kPowerOffRestMs);
  }
  model_.mode = DisplayUiMode::Blank;
  renderPowerOffFrame(0);
  dirty_ = false;
}

// Draws a power-off frame directly, outside tick(), since each step is timed.
void DisplayController::renderPowerOffFrame(int markOffsetY) {
  RenderActivity activity = computeActivity(millis());
  activity.markOffsetY = markOffsetY;
  renderer_.render(model_, activity);
}

void DisplayController::showReady() {
  clearContent();
  model_.mode = DisplayUiMode::Ready;
  resultUntilMs_ = 0;
  refreshReadyContent();
  markDirty();
}

void DisplayController::showQuantity(const String& itemText, const String& itemCode,
                                     const String& quantityText, std::size_t cursor, bool receiveMode,
                                     QuantityLookupState lookupState) {
  clearContent();
  model_.mode = DisplayUiMode::Quantity;
  model_.bodyKind = DisplayBodyKind::Quantity;
  model_.showPcStatus = true;
  model_.receiveQuantity = receiveMode;
  model_.quantityPrompt = receiveMode ? "Add quantity:" : "Change by:";
  model_.primary = itemText;
  model_.secondary = itemCode;
  model_.quantityText = quantityText;
  model_.quantityCursor = cursor;
  model_.actions = receiveMode ? "A + # Del C Cancel" : "A + B - # Del C Cancel";
  updateQuantityLookup(itemText, lookupState);
  markDirty();
}

void DisplayController::updateQuantity(const String& quantityText, std::size_t cursor) {
  model_.quantityText = quantityText;
  model_.quantityCursor = cursor;
  markDirty();
}

void DisplayController::updateQuantityLookup(const String& itemText,
                                             QuantityLookupState lookupState) {
  if (model_.mode != DisplayUiMode::Quantity) return;
  const String previousPrimary = model_.primary;
  const String previousHeader = model_.header;
  const DisplayRailStyle previousRail = model_.rail;
  model_.primary = itemText;
  switch (lookupState) {
    case QuantityLookupState::Pending:
      model_.header = "Scan details";
      model_.rail = DisplayRailStyle::Activity;
      break;
    case QuantityLookupState::Found:
      model_.header = "Part found";
      model_.rail = DisplayRailStyle::Static;
      break;
    case QuantityLookupState::NotFound:
      model_.header = model_.receiveQuantity ? "New part" : "Part not found";
      model_.rail = DisplayRailStyle::Static;
      break;
    case QuantityLookupState::Unavailable:
      model_.header = "Part details";
      model_.rail = DisplayRailStyle::Static;
      break;
  }
  if (model_.primary != previousPrimary || model_.header != previousHeader ||
      model_.rail != previousRail) {
    markDirty();
  }
}

void DisplayController::applyResult(const SyncResult& result) {
  clearContent();
  const bool completed = result.status == "completed";
  const bool warning = result.status == "completed_with_warning";
  const bool failed = result.status == "failed" || (!completed && !warning);
  model_.mode = failed ? DisplayUiMode::Error : (warning ? DisplayUiMode::Warning : DisplayUiMode::Success);
  model_.bodyKind = failed || warning ? DisplayBodyKind::Task : DisplayBodyKind::Amount;
  model_.showPcStatus = failed || warning;
  if (failed) {
    model_.rail = DisplayRailStyle::Static;
    model_.header = "Needs attention";
    model_.primary = result.message.length() > 0 ? result.message : String("Could not update inventory");
    model_.secondary = result.code.length() > 0 ? result.code : String("Try again");
    model_.actions = failureActions(result.code);
    resultUntilMs_ = 0;
  } else if (warning) {
    model_.rail = DisplayRailStyle::Static;
    model_.header = "Check result";
    model_.primary = result.itemName.length() > 0 ? result.itemName : String("Inventory updated");
    model_.secondary = result.message.length() > 0 ? result.message : String("Updated with warning");
    model_.tertiary = result.purposeLabel.length() > 0 ? result.purposeLabel : String("Review on your PC");
    model_.actions = "C Dismiss";
    resultUntilMs_ = millis() + kUiWarningDwellMs;
  } else {
    // The amount that was really booked.
    fillAmount(result.itemName.length() > 0 ? result.itemName : String("Inventory updated"), result.appliedDelta);
  }
  markDirty();
}

// The change in large digits with the part below it. The Ready screen after it starts clean.
void DisplayController::fillAmount(const String& item, int delta) {
  model_.mode = DisplayUiMode::Success;
  model_.bodyKind = DisplayBodyKind::Amount;
  model_.showPcStatus = false;
  model_.rail = DisplayRailStyle::None;
  model_.header = connectionTitle(model_.connectivity);
  model_.titleShowsPc = true;
  model_.amount = signedAmount(delta);
  model_.secondary = item;
  model_.actions = "C Menu";
  resultUntilMs_ = millis() + kUiSuccessDwellMs;
}

bool DisplayController::showResult(const SyncResult& result, bool fromLocalMode) {
  // Keep the result on the desktop while another screen owns the LCD.
  if (standby_ || overlayActive_ || model_.mode != DisplayUiMode::Ready) return false;
  applyResult(result);
  if (model_.mode == DisplayUiMode::Error && fromLocalMode) {
    // The scan may be hours old, so the screen names it.
    queueSync_.noteRejected();
    model_.header = connectionTitle(model_.connectivity);
    model_.showPcStatus = false;
    model_.titleShowsPc = true;
    model_.rail = DisplayRailStyle::None;
    model_.bodyKind = DisplayBodyKind::Status;
    model_.primary = "Scan rejected";
    model_.secondary = result.itemName.length() > 0 ? result.itemName : result.message;
    if (result.code.length() > 0) model_.secondary = withLead(result.code, model_.secondary);
  }
  tick();  // Render before an acknowledgment can be queued or another scan can arrive.
  return true;
}

void DisplayController::showLocalFailure(const SyncResult& result) {
  applyResult(result);
}

bool DisplayController::finishInteraction() {
  showReady();
  return false;
}

void DisplayController::dismissError() {
  if (model_.mode == DisplayUiMode::Error || model_.mode == DisplayUiMode::Warning) showReady();
}

void DisplayController::setStandby(bool standby) {
  standby_ = standby;
  renderer_.setPowerSave(standby);
  if (!standby) showReady();
}

void DisplayController::setContrast(uint8_t contrast) {
  renderer_.setContrast(contrast);
  markDirty();
}

void DisplayController::showOta(const String& text, int percent) {
  clearContent();
  standby_ = false;
  renderer_.setPowerSave(false);
  model_.mode = DisplayUiMode::Ota;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.primary = "Updating";
  model_.otaPercent = constrain(percent, 0, 100);
  if (text == "RESTARTING") {
    model_.secondary = "Restarting";
  } else if (text == "UPDATING") {
    model_.otaProgress = true;
    model_.secondary = String(model_.otaPercent) + "%";
  } else {
    model_.secondary = "Preparing";
  }
  markDirty();
}

// The code a failed setup step shows under its message. A step with no code shows none.
static String setupFailureCode(const String& status) {
  if (status == "SAVE FAILED") return kSetupNotSavedCode;
  if (status == "WIFI FAILED") return kWifiNotJoinedCode;
  if (status == "NETWORK ERROR") return kNetworkStartFailedCode;
  return String();
}

void DisplayController::showSetup(uint32_t pairingCode, const String& status) {
  clearContent();
  standby_ = false;
  renderer_.setPowerSave(false);
  model_.mode = DisplayUiMode::Setup;
  model_.showPcStatus = false;
  model_.setupCode = pairingCode;
  if (status == "BLE READY") {
    model_.bodyKind = DisplayBodyKind::Setup;
    model_.rail = DisplayRailStyle::None;
    model_.header = "Pair this scanner";
    model_.primary = "Open Inventatory on PC";
    model_.secondary = "Settings / Inventatory Scan";
  } else if (status == "PAIRING LOCKED") {
    model_.bodyKind = DisplayBodyKind::Result;
    model_.rail = DisplayRailStyle::Static;
    model_.header = "Pairing locked";
    model_.primary = "Press A to try again";
    model_.secondary = "Only if you started it";
    model_.tertiary = kPairingLockedCode;
  } else if (status == "CONNECTING WIFI") {
    model_.bodyKind = DisplayBodyKind::Task;
    model_.rail = DisplayRailStyle::Activity;
    model_.header = "Pairing";
    model_.primary = "Connecting to Wi-Fi";
    model_.secondary = "Keep Inventatory open";
  } else {
    model_.bodyKind = DisplayBodyKind::Result;
    model_.rail = DisplayRailStyle::Static;
    model_.header = "Pairing failed";
    model_.primary = status == "SAVE FAILED" ? "Could not save setup" : "Could not connect";
    model_.secondary = status == "WIFI FAILED" ? "Check Wi-Fi details" : "Try pairing again";
    model_.tertiary = setupFailureCode(status);
  }
  markDirty();
}

void DisplayController::showMenu(bool blocked, bool unreadable) {
  clearContent();
  model_.mode = DisplayUiMode::Menu;
  model_.bodyKind = DisplayBodyKind::List;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Menu";
  appendListRow(model_, "1  Quick labels");
  appendListRow(model_, "2  Device settings");
  if (unreadable) {
    appendListRow(model_, "3  Repair scan queue");
  } else if (blocked) {
    appendListRow(model_, "3  Discard stuck scan");
  }
  // The # key explains a problem; the menu offers it only while one stands.
  model_.actions = hasProblem() ? String("# Fault info C Back") : String("C Back");
  markDirty();
}

// Fault detail: the error code, what is wrong and what to do, and a QR code to its help page.
void DisplayController::showFaultDetail() {
  const char* codes[kStandingProblemCount];
  const std::size_t problems = standingProblemCodes(codes);
  if (problems == 0) {
    showReady();
    return;
  }
  clearContent();
  model_.mode = DisplayUiMode::FaultDetail;
  applyFaultDetail(codes[faultRotationIndex(millis(), problems, kFaultRotateMs)]);
  model_.actions = "C Back";
  markDirty();
}

bool DisplayController::showFailureHelp() {
  if (model_.mode != DisplayUiMode::Error || findFaultQr(failureCode_.c_str()) == nullptr) return false;
  clearContent();
  model_.mode = DisplayUiMode::FaultDetail;
  applyFaultDetail(failureCode_.c_str());
  model_.actions = "C Back";
  markDirty();
  return true;
}

const char* DisplayController::failureActions(const String& code) {
  failureCode_ = code;
  return findFaultQr(code.c_str()) != nullptr ? "# Help C Dismiss" : "C Dismiss";
}

// Explanation lines for one error code, narrow enough to stand beside the QR code.
void DisplayController::applyFaultDetail(const char* code) {
  struct Explanation {
    const char* code;
    const char* lines[4];
  };
  static constexpr Explanation kExplanations[] = {
      {kQueueUnreadableCode, {"Some scans", "are broken.", "Press 3 in", "the menu."}},
      {kSyncBlockedCode, {"PC won't", "take a scan.", "Press 3 in", "the menu."}},
      {kBatteryUnreadableCode, {"Can't read", "the battery.", "Check its", "wires."}},
      {kScannerFaultCode, {"Scan module", "not found.", "Turn it off", "and on."}},
      {kScanRejectedCode, {"Can't use", "this code.", "Add the part", "by hand."}},
      {kQueueFullCode, {"Memory full.", "Open", "Inventatory", "on your PC."}},
      {kScanNotSavedCode, {"Scan wasn't", "saved, so", "scan it", "again."}},
      {kRepairFailedCode, {"Couldn't", "repair it.", "Restart and", "try again."}},
      {kDiscardFailedCode, {"Couldn't", "delete it.", "Restart and", "try again."}},
      {kUpdateFailedCode, {"Update", "failed. The", "old version", "still works."}},
      {kNoUpdateCode, {"No update", "came. Open", "Inventatory", "on your PC."}},
      {kPrintNoReplyCode, {"No answer", "from the PC", "or the", "printer."}},
      {kPrintPcOfflineCode, {"No Wi-Fi,", "so it can't", "print.", ""}},
      {kPresetsNotLoadedCode, {"No labels", "yet. Open", "Inventatory", "on your PC."}},
  };
  model_.errorCode = code;
  model_.listRowCount = 0;
  for (const auto& explanation : kExplanations) {
    if (std::strcmp(code, explanation.code) != 0) continue;
    for (const char* line : explanation.lines) appendListRow(model_, line);
  }
}

void DisplayController::setScannerFault(bool fault) {
  if (model_.scannerFault == fault) return;
  model_.scannerFault = fault;
  model_.problemMark = hasProblem();
  // The footer offers # only while there is a fault.
  if (model_.mode == DisplayUiMode::Ready) refreshReadyContent();
  markDirty();
}

void DisplayController::showQuickLabels(const String* labels, std::size_t count, std::size_t page,
                                        bool snapshotReceived, bool pcSupportsQuickLabels) {
  clearContent();
  model_.mode = DisplayUiMode::QuickLabels;
  model_.header = "Quick labels";
  model_.showPcStatus = true;
  model_.actions = "C Back";
  if (!snapshotReceived) {
    model_.bodyKind = DisplayBodyKind::Task;
    model_.rail = DisplayRailStyle::Activity;
    model_.primary = "Getting labels";
    model_.secondary = "From your PC";
  } else if (!pcSupportsQuickLabels) {
    model_.bodyKind = DisplayBodyKind::Task;
    model_.rail = DisplayRailStyle::Static;
    model_.primary = "Update Inventatory";
    model_.secondary = "Quick labels unavailable";
  } else if (count == 0) {
    model_.bodyKind = DisplayBodyKind::Task;
    model_.rail = DisplayRailStyle::Static;
    model_.primary = "No labels yet";
    model_.secondary = "Add them on your PC";
  } else {
    model_.bodyKind = DisplayBodyKind::List;
    model_.rail = DisplayRailStyle::None;
    const std::size_t pages = (count + kQuickLabelsPerPage - 1U) / kQuickLabelsPerPage;
    model_.pageText = String(page + 1U) + "/" + pages;
    const auto first = page * kQuickLabelsPerPage;
    for (std::size_t index = 0; index < kQuickLabelsPerPage && first + index < count; ++index) {
      appendListRow(model_, String(index + 1U) + "  " + labels[first + index]);
    }
    if (pages > 1U) model_.actions = "D Next C Back";
  }
  markDirty();
}

void DisplayController::showQuickSettings() {
  clearContent();
  model_.mode = DisplayUiMode::QuickSettings;
  model_.bodyKind = DisplayBodyKind::List;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Device settings";
  appendListRow(model_, "1  Display");
  appendListRow(model_, "2  Energy");
  appendListRow(model_, "3  Pair with new PC");
  appendListRow(model_, "4  Software update");
  model_.actions = "C Back";
  markDirty();
}

void DisplayController::showDisplaySettings(uint8_t contrast, const String& backlightLabel) {
  clearContent();
  model_.mode = DisplayUiMode::DisplaySettings;
  model_.bodyKind = DisplayBodyKind::List;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Display";
  appendListRow(model_, "1  Contrast  " + String(contrast));
  appendListRow(model_, "2  Backlight  " + backlightLabel);
  model_.actions = "C Back";
  markDirty();
}

void DisplayController::showBacklight(const String& label, const String& detail, std::size_t index,
                                      std::size_t count) {
  showChoice(DisplayUiMode::Backlight, "Backlight", label, detail, index, count);
}

// Energy, in pages as Quick labels are: the switch, the two delays and dock mode, then the battery capacity.
// Each delay opens its own picker, and the capacity is typed in.
void DisplayController::showEnergySaving(bool enabled, const String& sleepLabel, const String& powerOffLabel,
                                         bool dockMode, std::size_t page, const String& batteryLabel) {
  clearContent();
  model_.mode = DisplayUiMode::EnergySaving;
  model_.bodyKind = DisplayBodyKind::List;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Energy";
  model_.pageText = String(page + 1U) + "/" + kEnergyPageCount;
  if (page == 0) {
    appendListRow(model_, String("1  Enabled  ") + (enabled ? "On" : "Off"));
    appendListRow(model_, "2  Sleep after  " + sleepLabel);
    appendListRow(model_, "3  Turn off after  " + powerOffLabel);
    appendListRow(model_, String("4  Dock mode  ") + (dockMode ? "On" : "Off"));
  } else {
    appendListRow(model_, "1  Battery  " + batteryLabel);
  }
  model_.actions = "D Next C Back";
  markDirty();
}

// The typed battery capacity: the value so far, and a line below it saying what the keys do.
void DisplayController::showBatteryCapacityEntry(const String& value, const String& detail) {
  clearContent();
  model_.mode = DisplayUiMode::BatteryCapacity;
  model_.bodyKind = DisplayBodyKind::Choice;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Battery";
  model_.primary = value;
  model_.secondary = detail;
  model_.actions = "A Save C Back";
  markDirty();
}

void DisplayController::showSleepAfter(const String& label, const String& detail, std::size_t index,
                                       std::size_t count) {
  showChoice(DisplayUiMode::SleepAfter, "Sleep after", label, detail, index, count);
}

void DisplayController::showPowerOffAfter(const String& label, const String& detail, std::size_t index,
                                          std::size_t count) {
  showChoice(DisplayUiMode::PowerOffAfter, "Turn off after", label, detail, index, count);
}

void DisplayController::showChoice(DisplayUiMode mode, const char* header, const String& label,
                                   const String& detail, std::size_t index, std::size_t count) {
  clearContent();
  model_.mode = mode;
  model_.bodyKind = DisplayBodyKind::Choice;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = header;
  model_.primary = label;
  model_.secondary = detail;
  model_.choiceIndex = index;
  model_.choiceCount = count;
  model_.actions = "A - B + C Back";
  markDirty();
}

void DisplayController::showContrast(uint8_t contrast) {
  clearContent();
  model_.mode = DisplayUiMode::Contrast;
  model_.bodyKind = DisplayBodyKind::Contrast;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Display contrast";
  model_.primary = String(contrast);
  model_.actions = "A - B + C Cancel";
  markDirty();
}

void DisplayController::showResetConfirm() {
  clearContent();
  model_.mode = DisplayUiMode::ConfirmReset;
  model_.bodyKind = DisplayBodyKind::Confirm;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Pair with new PC?";
  model_.primary = "Saved Wi-Fi is erased";
  model_.secondary = "Queued scans are kept";
  model_.actions = "A Confirm C Cancel";
  markDirty();
}

void DisplayController::showUpdateConfirm(const String& version) {
  clearContent();
  standby_ = false;
  renderer_.setPowerSave(false);
  model_.mode = DisplayUiMode::ConfirmReset;
  model_.bodyKind = DisplayBodyKind::Confirm;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Install update?";
  model_.primary = String("Version ") + version;
  model_.secondary = "Takes about a minute";
  model_.actions = "A Install C Cancel";
  markDirty();
}

void DisplayController::showDiscardConfirm() {
  clearContent();
  model_.mode = DisplayUiMode::ConfirmReset;
  model_.bodyKind = DisplayBodyKind::Confirm;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Skip stuck scan?";
  model_.primary = "Oldest queued scan";
  model_.secondary = "It is deleted for good";
  model_.actions = "A Discard C Cancel";
  markDirty();
}

void DisplayController::showRepairConfirm(bool everyScanLost) {
  clearContent();
  model_.mode = DisplayUiMode::ConfirmReset;
  model_.bodyKind = DisplayBodyKind::Confirm;
  model_.rail = DisplayRailStyle::None;
  model_.showPcStatus = false;
  model_.header = "Repair scan queue?";
  model_.primary = everyScanLost ? "Queued scans cannot be read" : "Unreadable scans are lost";
  model_.secondary = everyScanLost ? "Repair deletes them for good" : "Readable ones are kept";
  model_.actions = "A Repair C Cancel";
  markDirty();
}

void DisplayController::showPrinting(const String& label) {
  clearContent();
  model_.mode = DisplayUiMode::Printing;
  model_.bodyKind = DisplayBodyKind::Task;
  model_.rail = DisplayRailStyle::Activity;
  model_.showPcStatus = true;
  model_.header = "Printing label";
  model_.primary = label;
  model_.secondary = "Waiting for printer";
  model_.actions = "C Cancel";
  markDirty();
}

void DisplayController::showQuickLabelPrintResult(bool success, const String& message, const String& code) {
  clearContent();
  model_.mode = success ? DisplayUiMode::Success : DisplayUiMode::Error;
  model_.bodyKind = DisplayBodyKind::Result;
  model_.rail = DisplayRailStyle::Static;
  model_.showPcStatus = true;
  model_.header = success ? "Done" : "Print failed";
  model_.primary = success ? String("Label sent") : message;
  // The code takes the hint's place; a long message wraps over the line a third line would use.
  model_.secondary = success ? message : (code.length() > 0 ? code : String("Check it on your PC"));
  model_.actions = success ? String() : String(failureActions(code));
  resultUntilMs_ = success ? millis() + kUiSuccessDwellMs : 0;
  markDirty();
}

void DisplayController::setBatteryStatus(int percent, bool charging, bool chargeDone, const String& estimate) {
  if (model_.batteryPercent == percent && model_.batteryCharging == charging &&
      model_.batteryChargeDone == chargeDone && model_.batteryEstimate == estimate) {
    return;
  }
  model_.batteryPercent = percent;
  model_.batteryCharging = charging;
  model_.batteryChargeDone = chargeDone;
  model_.batteryEstimate = estimate;
  markDirty();
}

void DisplayController::showBatteryCard(bool charging, bool chargeDone, int percent, const String& estimate,
                                        unsigned long dwellMs) {
  overlay_ = DisplayModel();
  overlay_.mode = DisplayUiMode::BatteryCard;
  overlay_.bodyKind = DisplayBodyKind::Task;
  overlay_.rail = DisplayRailStyle::None;
  overlay_.primary = !charging ? "On battery" : (chargeDone || percent >= 100) ? "Charged" : "Charging";
  overlay_.secondary = estimate.length() > 0 ? estimate : String("Estimating time");
  overlay_.batteryPercent = percent;
  overlay_.batteryCharging = charging;
  overlay_.batteryChargeDone = chargeDone;
  overlay_.batteryEstimate = estimate;
  overlayActive_ = true;
  overlayStartedAt_ = millis();
  overlayUntilMs_ = overlayStartedAt_ + dwellMs;
  markDirty();
}

void DisplayController::showCountdownWarning(const String& title, const String& detail, const String& note,
                                             int countdownSeconds, int countdownPercent) {
  overlay_ = DisplayModel();
  overlay_.mode = DisplayUiMode::CountdownWarning;
  overlay_.bodyKind = DisplayBodyKind::Task;
  overlay_.rail = DisplayRailStyle::None;
  overlay_.primary = title;
  overlay_.secondary = detail;
  overlay_.tertiary = note;
  overlay_.countdownSeconds = countdownSeconds;
  overlay_.countdownPercent = countdownPercent;
  overlayActive_ = true;
  overlayStartedAt_ = millis();
  overlayUntilMs_ = 0;
  markDirty();
}

void DisplayController::clearOverlay() {
  if (!overlayActive_) return;
  overlayActive_ = false;
  markDirty();
}

RenderActivity DisplayController::computeActivity(unsigned long now) const {
  const DisplayModel& shown = shownModel();
  RenderActivity activity;
  activity.bloomStage = shown.mode == DisplayUiMode::Splash ? bootBloomStage(now - splashShownAt_) : kBootBloomStages;
  if (shown.mode == DisplayUiMode::Ready && shown.bodyKind == DisplayBodyKind::Sync) {
    activity.syncBarW = syncBarW_;
    activity.syncSentPx = syncSentPx_;
    activity.syncConfirmedPx = syncConfirmedPx_;
  }
  if (shown.rail == DisplayRailStyle::Activity) {
    activity.railActivityOffset = uiRailSweepOffset(
        now, style::kRailActivityStepMs, style::kRailActivityTravel,
        style::kRailActivityStepsPerLeg);
  }
  if (shown.mode == DisplayUiMode::Quantity) {
    activity.quantityCursorVisible = !uiActivityAlternate(now);
  }
  // Only the shown screen animates; the top bar is hidden under an overlay.
  if (!overlayActive_) {
    const bool hasEstimate = model_.batteryPercent >= 0 && model_.batteryEstimate.length() > 0;
    activity.headerPage = static_cast<uint8_t>(headerPageAt(now, hasEstimate));
  } else if (overlay_.mode == DisplayUiMode::BatteryCard) {
    activity.cardFillStep = batteryCardFillStep(now - overlayStartedAt_);
  } else if (overlay_.mode == DisplayUiMode::PowerWarning) {
    activity.powerBarFillPx = powerOffBarFillPx(now - overlayStartedAt_, style::kPowerBarFillW);
  }
  return activity;
}

bool DisplayController::activityEquals(const RenderActivity& a, const RenderActivity& b) {
  return a.quantityCursorVisible == b.quantityCursorVisible &&
         a.railActivityOffset == b.railActivityOffset &&
         a.headerPage == b.headerPage && a.cardFillStep == b.cardFillStep &&
         a.bloomStage == b.bloomStage && a.powerBarFillPx == b.powerBarFillPx &&
         a.syncBarW == b.syncBarW && a.syncSentPx == b.syncSentPx && a.syncConfirmedPx == b.syncConfirmedPx;
}

void DisplayController::tick() {
  const auto now = millis();
  if (uiDeadlineReached(now, resultUntilMs_)) {
    resultUntilMs_ = 0;
    if (uiResultDwellMayExpire(model_.mode == DisplayUiMode::Success ||
                               model_.mode == DisplayUiMode::Warning)) {
      showReady();
    }
  }
  if (overlayActive_ && uiDeadlineReached(now, overlayUntilMs_)) {
    overlayActive_ = false;
    markDirty();
  }
  // Standing problems take turns on the Ready screen, one code every kFaultRotateMs. The fault screen keeps its
  // code, because a phone needs time to read the QR code.
  const char* codes[kStandingProblemCount];
  const std::size_t problems = standingProblemCodes(codes);
  if (problems > 0 && model_.mode == DisplayUiMode::Ready &&
      model_.errorCode != codes[faultRotationIndex(now, problems, kFaultRotateMs)]) {
    refreshReadyContent();
    markDirty();
  }
  stepSyncBar(now);
  updateQueueView(now);
  // The screen is off. setStandby(false) draws it again.
  if (standby_) return;
  const RenderActivity activity = computeActivity(now);
  if (!activityEquals(activity, lastActivity_)) dirty_ = true;
  if (!dirty_) {
    if (now - lastStartLineRecoveryMs_ >= hardware::kLcdStartLineRecoveryIntervalMs) {
      renderer_.normalizeStartLine();
      lastStartLineRecoveryMs_ = now;
    }
    return;
  }
  lastActivity_ = activity;
  if (!overlayActive_ && model_.mode == DisplayUiMode::Quantity && queueSync_.waiting(now)) {
    // Keep the part and editable quantity intact while earlier scans are stuck.
    const String title = model_.header;
    model_.header = "Waiting for PC";
    renderer_.render(model_, activity);
    model_.header = title;
  } else {
    renderer_.render(shownModel(), activity);
  }
  dirty_ = false;
  lastStartLineRecoveryMs_ = now;
}

}  // namespace inventatory_scan
