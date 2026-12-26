// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// What the screen shows of the talk with the PC: news, the connection, and quick labels.
#include "app/inventatory_scan_app.h"

#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanUiPolicy.h"

namespace inventatory_scan {

const char* InventatoryScanApp::syncMode() const {
  if (updating()) return "ota";
  if (powerMode_ == PowerMode::Standby) return "standby";
  if (state_ == State::AwaitQuantity) return "await_quantity";
  if (state_ == State::PrintingLabel) return "label_print";
  return "ready";
}

void InventatoryScanApp::showNews() {
  PcSync::News news;
  if (!sync_.takeNews(news)) return;

  // Shown on the Ready screen only; the update starts when the user presses D there.
  if (news.answered) noteFirmwareOffer(news.firmwareOffer);
  if (news.answered && state_ == State::QuickLabels) showQuickLabels();
  if (news.print != PcSync::Print::None) showPrintNews(news);
  switch (news.lookup) {
    case PcSync::Lookup::None:
      break;
    case PcSync::Lookup::Found:
      display_.updateQuantityLookup(news.partName, QuantityLookupState::Found);
      break;
    case PcSync::Lookup::NotFound:
      display_.updateQuantityLookup(pendingScanType_ == PendingScanType::ComponentDataMatrix
                                        ? String("Not in inventory")
                                        : String("Unknown inventory ID"),
                                    QuantityLookupState::NotFound);
      break;
    case PcSync::Lookup::Unavailable:
      display_.updateQuantityLookup("Lookup unavailable", QuantityLookupState::Unavailable);
      break;
  }
  updateConnectivityDisplay();
  if (news.hasResult) showScanResult(news.result);
}

void InventatoryScanApp::showPrintNews(const PcSync::News& news) {
  state_ = State::Idle;
  if (news.print == PcSync::Print::NoReply) {
    display_.showQuickLabelPrintResult(false, "PC OR PRINTER OFFLINE", kPrintNoReplyCode);
    return;
  }
  display_.showQuickLabelPrintResult(news.print == PcSync::Print::Printed,
                                     news.printMessage.length() > 0 ? news.printMessage : "PRINT RESULT UNKNOWN");
}

// Acknowledged only once it was on the screen. Until then the PC keeps it, for example while the next tube is scanned.
void InventatoryScanApp::showScanResult(const SyncResult& result) {
  // The queue screen counts scans made without the PC, so their successes need no screen of their own.
  const bool madeOffline = sync_.madeOffline(result);
  const bool counted = madeOffline && result.status == "completed";
  if (counted || (state_ == State::Idle && display_.showResult(result, madeOffline))) sync_.acknowledge(result);
}

DisplayConnectivityState InventatoryScanApp::connectivityState() const {
  if (!link_.wifiConnected()) {
    return powerMode_ == PowerMode::Normal ? DisplayConnectivityState::WifiConnecting
                                           : DisplayConnectivityState::Offline;
  }
  if (!sync_.pcOnline()) return DisplayConnectivityState::PcSearching;
  return sync_.busy() ? DisplayConnectivityState::Syncing : DisplayConnectivityState::Online;
}

void InventatoryScanApp::updateConnectivityDisplay() {
  sync_.noteOfflineScans();
  display_.setQueueUnreadable(outbox_.unreadable());
  display_.setSyncBlocked(sync_.blocked());
  display_.setConnectivity(connectivityState(), outbox_.size(), outbox_.desktopPending());
  if (state_ == State::AwaitQuantity && sync_.lookupOpen()) {
    const bool wifiOnline = link_.wifiConnected();
    display_.updateQuantityLookup(wifiOnline ? String("Checking inventory") : String("Waiting for PC"),
                                  wifiOnline ? QuantityLookupState::Pending : QuantityLookupState::Unavailable);
  }
}

void InventatoryScanApp::openQuickLabels() {
  state_ = State::QuickLabels;
  sync_.refreshQuickLabels();
  showQuickLabels();
}

void InventatoryScanApp::showQuickLabels() {
  const auto& labels = sync_.quickLabels();
  // Past the last page, or the list got shorter.
  if (quickLabelPage_ * kQuickLabelsPerPage >= labels.count) quickLabelPage_ = 0;
  display_.showQuickLabels(labels.texts, labels.count, quickLabelPage_, labels.received, labels.supported);
}

void InventatoryScanApp::requestQuickLabelPrint(uint8_t label) {
  if (!sync_.canPrint(label)) {
    display_.showQuickLabelPrintResult(false, "REFRESH PRESETS FIRST", kPresetsNotLoadedCode);
    state_ = State::Idle;
    return;
  }
  if (!link_.wifiConnected()) {
    display_.showQuickLabelPrintResult(false, "PC OFFLINE", kPrintPcOfflineCode);
    state_ = State::Idle;
    return;
  }
  sync_.startPrint(label);
  state_ = State::PrintingLabel;
  display_.showPrinting(sync_.quickLabels().texts[label - 1]);
}

}  // namespace inventatory_scan
