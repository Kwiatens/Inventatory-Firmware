// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "app/inventatory_scan_app.h"

#include "InventatoryScanCore.h"
#include "InventatoryScanErrorCodes.h"
#include "InventatoryScanUiPolicy.h"
#include "config/config.h"
#include "config/version.h"
#include "log/device_log.h"

#include <WiFi.h>

namespace inventatory_scan {

namespace {

constexpr unsigned long kQuickLabelPrintRetryWindowMs = 10000UL;

}  // namespace

bool InventatoryScanApp::pauseNetworkForSetupTransition(unsigned long timeoutMs) {
  const bool wasPaused = networkPaused_.load();
  const bool wasPowerOffRequested = networkPowerOffRequested_.load();
  networkPowerOffRequested_ = true;
  networkPauseAcknowledged_ = false;
  networkPaused_ = true;

  const auto pauseDeadline = millis() + timeoutMs;
  while (networkTask_.load() != nullptr && !networkPauseAcknowledged_ &&
         static_cast<long>(pauseDeadline - millis()) > 0) {
    delay(1);
  }
  if (networkTask_.load() != nullptr && !networkPauseAcknowledged_) {
    networkPowerOffRequested_ = wasPowerOffRequested;
    networkPaused_ = wasPaused;
    return false;
  }
  return true;
}

void InventatoryScanApp::resumeNetworkAfterSetupTransition() {
  networkPowerOffRequested_ = false;
  networkPaused_ = false;
}

void InventatoryScanApp::sendDebugMessage(const String& message, const String& level) {
  if (networkPaused_ || !WiFi.isConnected() || trimCopy(message).length() == 0) {
    return;
  }
  if (networkMutex_ == nullptr || xSemaphoreTake(networkMutex_, pdMS_TO_TICKS(5)) != pdTRUE) return;
  if (!debugJobPending_) {
    debugJobMessage_ = message;
    debugJobLevel_ = level;
    debugJobPending_ = true;
  }
  xSemaphoreGive(networkMutex_);
}

bool InventatoryScanApp::startNetworkWorker() {
  if (networkTask_.load() != nullptr) return true;
  // Core 1 may read the handle at any time, so it is kept once a worker exists.
  if (networkMutex_.load() == nullptr) {
    networkMutex_ = xSemaphoreCreateMutex();
    if (networkMutex_.load() == nullptr) {
      deviceLog.println("Network worker: mutex allocation failed");
      return false;
    }
  }

  networkTaskStartReleased_ = false;
  TaskHandle_t createdTask = nullptr;
  const auto created = xTaskCreatePinnedToCore(networkTaskEntry, "inventatory-net", 8192, this, 1,
                                                &createdTask, 0);
  if (created != pdPASS) {
    // Core 1 creates the worker and no worker is running, so this is safe here.
    deviceLog.println("Network worker: task allocation failed");
    vSemaphoreDelete(networkMutex_.load());
    networkMutex_ = nullptr;
    return false;
  }

  // The worker waits on this flag so an early failure cannot race handle publication.
  networkTask_ = createdTask;
  networkTaskStartReleased_ = true;
  return true;
}

void InventatoryScanApp::networkTaskEntry(void* context) {
  static_cast<InventatoryScanApp*>(context)->networkTaskLoop();
}

void InventatoryScanApp::networkTaskLoop() {
  while (!networkTaskStartReleased_.load()) vTaskDelay(pdMS_TO_TICKS(1));

  const bool clientReady = client_.begin(clientConfig_);
  networkInitializationSucceeded_ = clientReady;
  networkInitializationComplete_ = true;
  if (!clientReady) {
    deviceLog.println("Network worker: client initialization failed");
    networkStarted_ = false;
    networkTask_ = nullptr;
    vTaskDelete(nullptr);
    return;
  }
  wifiStarted_ = true;
  networkStarted_ = true;
  for (;;) {
    if (networkPaused_) {
      if (!networkPauseAcknowledged_) {
        client_.end();
        if (networkPowerOffRequested_) {
          WiFi.disconnect(true);
          WiFi.mode(WIFI_OFF);
          wifiStarted_ = false;
          wifiConnectedReported_ = false;
        }
        networkPauseAcknowledged_ = true;
      }
      vTaskDelay(pdMS_TO_TICKS(10));
      continue;
    }

    if (networkPauseAcknowledged_) {
      networkPauseAcknowledged_ = false;
      client_.begin(clientConfig_);
      wifiStarted_ = true;
      lastReconnectAttempt_ = 0;
      wifiConnectedReported_ = false;
    }

    reconnectWiFiWorker();

    String requestId;
    String payload;
    String debugMessage;
    String debugLevel;
    bool hasSync = false;
    bool hasDebug = false;
    if (xSemaphoreTake(networkMutex_, pdMS_TO_TICKS(10)) == pdTRUE) {
      if (syncJobPending_) {
        requestId = syncJobRequestId_;
        payload = syncJobPayload_;
        syncJobPending_ = false;
        syncJobRequestId_.clear();
        syncJobPayload_.clear();
        hasSync = true;
      } else if (debugJobPending_) {
        debugMessage = debugJobMessage_;
        debugLevel = debugJobLevel_;
        debugJobPending_ = false;
        debugJobMessage_.clear();
        debugJobLevel_.clear();
        hasDebug = true;
      }
      xSemaphoreGive(networkMutex_);
    }

    if (hasSync) {
      int status = 0;
      String body;
      const bool sent = WiFi.isConnected() && client_.postSync(payload, status, body);
      if (!sent) {
        // Logged here because only the client knows why the exchange failed.
        deviceLog.print("Sync: no authenticated answer, ");
        deviceLog.println(WiFi.isConnected() ? client_.lastFailure() : "Wi-Fi down");
      }
      if (xSemaphoreTake(networkMutex_, portMAX_DELAY) == pdTRUE) {
        syncResultRequestId_ = requestId;
        syncResultSent_ = sent;
        syncResultStatus_ = status;
        syncResultBody_ = body;
        syncResultPending_ = true;
        xSemaphoreGive(networkMutex_);
      }
    } else if (hasDebug && WiFi.isConnected()) {
      deviceLog.print("Scanner diagnostic [");
      deviceLog.print(debugLevel.c_str());
      deviceLog.print("]: ");
      deviceLog.println(debugMessage.c_str());
    }

    vTaskDelay(pdMS_TO_TICKS(10));
  }
}

bool InventatoryScanApp::queueSyncJob(const String& requestId, const String& payload) {
  if (!networkStarted_ || networkMutex_ == nullptr || xSemaphoreTake(networkMutex_, pdMS_TO_TICKS(5)) != pdTRUE) {
    return false;
  }
  const bool available = !syncJobPending_ && !syncResultPending_;
  if (available) {
    syncJobRequestId_ = requestId;
    syncJobPayload_ = payload;
    syncJobPending_ = true;
  }
  xSemaphoreGive(networkMutex_);
  return available;
}

void InventatoryScanApp::reconnectWiFiWorker() {
  if (!wifiStarted_) {
    return;
  }

  if (powerMode_ == PowerMode::Standby) {
    return;
  }

  if (WiFi.status() == WL_CONNECTED) {
    if (!wifiConnectedReported_) {
      wifiConnectedReported_ = true;
      lastSyncAttempt_ = 0;
      // Keep provisioning details off the serial console.
      deviceLog.println("Local Wi-Fi connected");
    }
    return;
  }

  wifiConnectedReported_ = false;
  pcOnline_ = false;
  if (lastReconnectAttempt_ != 0 && millis() - lastReconnectAttempt_ < WIFI_RECONNECT_INTERVAL_MS) {
    return;
  }
  lastReconnectAttempt_ = millis();

  if (provisionedSettings_.wifiSsid.length() == 0) {
    deviceLog.println("Wi-Fi setup is incomplete; staying offline.");
    return;
  }

  deviceLog.println("Reconnecting to saved local Wi-Fi.");
  WiFi.begin(provisionedSettings_.wifiSsid.c_str(), provisionedSettings_.wifiPassword.c_str());
}

String InventatoryScanApp::syncMode() const {
  if (otaRequested_ || otaActive_) return "ota";
  if (powerMode_ == PowerMode::Standby) return "standby";
  if (state_ == State::AwaitQuantity) return "await_quantity";
  if (state_ == State::PrintingLabel) return "label_print";
  return "ready";
}

// The queue can load late, after a repair or a flash failure. Its scans keep the id they were made under, and the PC
// takes them only from a scanner with that name. The worker reads the name when it goes on after a pause. It has no
// request to send now, so it pauses at once.
void InventatoryScanApp::useDeviceIdOfQueue() {
  if (!pauseNetworkForSetupTransition()) return;
  clientConfig_.deviceId = outbox_.deviceId();
  resumeNetworkAfterSetupTransition();
}

void InventatoryScanApp::maybeSync() {
  if (!WiFi.isConnected()) {
    pcOnline_ = false;
    return;
  }
  const unsigned long interval = (!outbox_.empty() || outbox_.desktopPending() || pendingResultAck_.length() > 0 ||
                                  pendingQuickLabelPrintId_.length() > 0 ||
                                  (state_ == State::QuickLabels && !quickLabelSnapshotReceived_))
                                     ? 1000UL
                                     : 5000UL;
  if (syncInFlight_ || (lastSyncAttempt_ != 0 && millis() - lastSyncAttempt_ < interval)) return;
  if (outbox_.loaded() && outbox_.deviceId() != clientConfig_.deviceId) {
    useDeviceIdOfQueue();
    return;
  }

  DeviceEventRecord events[kSyncBatchSize];
  std::size_t eventCount = 0;
  const auto readOldestScans = [&] {
    while (eventCount < kSyncBatchSize && outbox_.peek(eventCount, events[eventCount])) ++eventCount;
  };
  readOldestScans();
  // After a flash failure the waiting scans look missing until the queue is read again. An unreadable queue waits
  // for the repair instead.
  const bool scansMayWait = !outbox_.loaded() || !outbox_.empty();
  if (eventCount == 0 && scansMayWait && !outbox_.unreadable() && outbox_.reload()) readOldestScans();
  if (eventCount > 0) {
    lastSyncHeadEventId_ = events[0].eventId;
  } else {
    lastSyncHeadEventId_.clear();
  }
  String acknowledgements[1];
  const std::size_t ackCount = pendingResultAck_.length() > 0 ? 1U : 0U;
  if (ackCount > 0) acknowledgements[0] = pendingResultAck_;
  QuickLabelPrintRequest quickLabelPrint;
  const QuickLabelPrintRequest* quickLabelPrintPtr = nullptr;
  if (pendingQuickLabelPrintId_.length() > 0) {
    quickLabelPrint.requestId = pendingQuickLabelPrintId_;
    quickLabelPrint.presetIndex = pendingQuickLabelPresetIndex_;
    quickLabelPrint.revision = pendingQuickLabelRevision_;
    quickLabelPrintPtr = &quickLabelPrint;
  }
  // After a restored backup the PC holds back every scan until the scanner reports none waiting. A queue that
  // is not loaded may still hold scans that go out later.
  const std::size_t waiting = outbox_.loaded() ? outbox_.size() : 1U;
  const auto requestId = clientConfig_.deviceId + String("-sync-") + String(syncSequence_++);
  const auto payload = buildSyncRequestJson(requestId, clientConfig_.deviceId, kFirmwareVersion, syncMode(),
                                            WiFi.RSSI(), waiting, events, eventCount,
                                            acknowledgements, ackCount, activeLookupId_, activeLookupCode_, quickLabelPrintPtr);
  if (queueSyncJob(requestId, payload)) {
    syncInFlight_ = true;
    lastSyncAttempt_ = millis();
  }
}

void InventatoryScanApp::processNetworkResult() {
  if (networkMutex_ == nullptr || xSemaphoreTake(networkMutex_, 0) != pdTRUE) return;
  if (!syncResultPending_) {
    xSemaphoreGive(networkMutex_);
    return;
  }
  const auto requestId = syncResultRequestId_;
  const auto sent = syncResultSent_;
  const auto status = syncResultStatus_;
  const auto body = syncResultBody_;
  syncResultPending_ = false;
  syncResultBody_.clear();
  xSemaphoreGive(networkMutex_);
  syncInFlight_ = false;

  if (!sent || status != 200) {
    pcOnline_ = false;
    deviceLog.print("POST /api/v1/device/sync failed, status ");
    deviceLog.println(status);
    // An authenticated 5xx may mean the desktop already printed but could not fit its response in
    // the body budget. Keep the request so the cached result is delivered without printing twice.
    const bool retryableServerFailure = sent && status >= 500 && status <= 599;
    // A lost reply does not prove the desktop did not print. Repeating the same request id is safe
    // (the desktop caches the result), so give up only after the retry window.
    const bool withinPrintRetryWindow =
        millis() - quickLabelPrintHeardAt_ < kQuickLabelPrintRetryWindowMs;
    if (pendingQuickLabelPrintId_.length() > 0 && !retryableServerFailure && !withinPrintRetryWindow) {
      pendingQuickLabelPrintId_.clear();
      pendingQuickLabelPresetIndex_ = 0;
      state_ = State::Idle;
      display_.showQuickLabelPrintResult(false, "PC OR PRINTER OFFLINE", kPrintNoReplyCode);
    }
    // An authenticated 4xx or 5xx refuses the head event. Both count toward "Sync blocked", so a
    // server that keeps failing is visible to the operator, not retried silently forever.
    if (sent && status >= 400 && status <= 599) {
      DeviceEventRecord front;
      if (!outbox_.empty() && outbox_.peek(0, front) && front.eventId == lastSyncHeadEventId_) {
        if (outboxBlockedHead_.recordRefusal()) display_.setSyncBlocked(true);
      }
    }
    return;
  }

  auto response = parseSyncResponseJson(body);
  if (!response.valid || response.requestId != requestId) {
    pcOnline_ = false;
    deviceLog.println("Invalid protocol v1 sync response.");
    // The reply was signed, so the desktop sent it. One it keeps sending that this firmware cannot read
    // would stall the queue silently, so it counts toward "Sync blocked" like a refusal.
    DeviceEventRecord front;
    if (!outbox_.empty() && outbox_.peek(0, front) && front.eventId == lastSyncHeadEventId_) {
      if (outboxBlockedHead_.recordRefusal()) display_.setSyncBlocked(true);
    }
    return;
  }
  prepareSyncResponseForDisplay(response);
  pcOnline_ = true;
  pendingResultAck_.clear();
  handleSyncResponse(response);
}

void InventatoryScanApp::finishQuickLabelPrint(const SyncResponse& response) {
  const bool success = response.quickLabelPrintStatus == "completed";
  const auto message = response.quickLabelPrintMessage.length() > 0 ? response.quickLabelPrintMessage
                                                                     : response.quickLabelPrintCode;
  pendingQuickLabelPrintId_.clear();
  pendingQuickLabelPresetIndex_ = 0;
  state_ = State::Idle;
  display_.showQuickLabelPrintResult(success, message.length() > 0 ? message : "PRINT RESULT UNKNOWN");
}

void InventatoryScanApp::handleSyncResponse(const SyncResponse& response) {
  // Shown on the Ready screen only; the update starts when the user presses D there.
  noteFirmwareOffer(response.firmwareOffer);
  if (response.hasQuickLabels) {
    quickLabelSnapshotReceived_ = true;
    pcSupportsQuickLabels_ = true;
    quickLabelPresetCount_ = 0;
    quickLabelRevision_ = response.quickLabelRevision;
    for (std::size_t index = 0; index < response.quickLabelPresetCount && index < kQuickLabelPresetLimit; ++index) {
      if (response.quickLabelPresets[index].length() > 0 &&
          response.quickLabelPresets[index].length() <= kQuickLabelPresetTextLimit) {
        quickLabelPresets_[quickLabelPresetCount_++] = response.quickLabelPresets[index];
      }
    }
    if (quickLabelPage_ * kQuickLabelsPerPage >= quickLabelPresetCount_) quickLabelPage_ = 0;
    if (state_ == State::QuickLabels) {
      display_.showQuickLabels(quickLabelPresets_, quickLabelPresetCount_, quickLabelPage_,
                               quickLabelSnapshotReceived_, pcSupportsQuickLabels_);
    }
  } else if (state_ == State::QuickLabels) {
    // No quick-label extension in the response: the paired desktop is older.
    quickLabelSnapshotReceived_ = true;
    pcSupportsQuickLabels_ = false;
    display_.showQuickLabels(quickLabelPresets_, quickLabelPresetCount_, quickLabelPage_,
                             quickLabelSnapshotReceived_, pcSupportsQuickLabels_);
  }
  if (response.hasQuickLabelPrintResult && response.quickLabelPrintRequestId == pendingQuickLabelPrintId_) {
    quickLabelPrintHeardAt_ = millis();
    if (response.quickLabelPrintStatus != "pending") finishQuickLabelPrint(response);
  }
  std::size_t prefix = 0;
  while (prefix < response.acceptedCount) {
    DeviceEventRecord front;
    if (!outbox_.peek(prefix, front)) break;
    bool accepted = false;
    for (std::size_t index = 0; index < response.acceptedCount; ++index) {
      if (response.acceptedEventIds[index] == front.eventId) {
        accepted = true;
        break;
      }
    }
    if (!accepted) break;
    ++prefix;
  }
  const auto pending = response.pendingCount >= 0 ? static_cast<uint16_t>(response.pendingCount)
      : static_cast<uint16_t>(min(65535U, static_cast<unsigned>(outbox_.desktopPending() + prefix)));
  if (!outbox_.acceptPrefix(prefix, pending)) {
    display_.setSyncBlocked(true);
    return;
  }
  if (prefix || outbox_.empty()) {
    outboxBlockedHead_.recordProgress();
    display_.setSyncBlocked(false);
  } else {
    DeviceEventRecord front;
    if (!outbox_.empty() && outbox_.peek(0, front) && front.eventId == lastSyncHeadEventId_) {
      if (outboxBlockedHead_.recordRefusal()) display_.setSyncBlocked(true);
    }
  }
  if (isCurrentLookupResult(response, activeLookupId_)) {
    lookupMissCount_ = 0;
    if (response.lookupStatus == "found" && response.lookupItemName.length() > 0) {
      const auto lookupText = response.lookupPurposeLabel.length() > 0
                                  ? response.lookupItemName + " | " + response.lookupPurposeLabel
                                  : response.lookupItemName;
      display_.updateQuantityLookup(lookupText, QuantityLookupState::Found);
      activeLookupId_.clear();
      activeLookupCode_.clear();
    } else if (response.lookupStatus == "not_found") {
      display_.updateQuantityLookup(pendingScanType_ == PendingScanType::ComponentDataMatrix
                                        ? String("Not in inventory")
                                        : String("Unknown inventory ID"),
                                    QuantityLookupState::NotFound);
      activeLookupId_.clear();
      activeLookupCode_.clear();
    } else if (response.lookupStatus == "unavailable") {
      display_.updateQuantityLookup("Lookup unavailable", QuantityLookupState::Unavailable);
      activeLookupId_.clear();
      activeLookupCode_.clear();
    }
  } else if (activeLookupId_.length() > 0 && ++lookupMissCount_ >= 3U) {
    display_.updateQuantityLookup("Lookup unavailable", QuantityLookupState::Unavailable);
    activeLookupId_.clear();
    activeLookupCode_.clear();
    lookupMissCount_ = 0;
  }
  updateConnectivityDisplay();
  if (!response.hasResult) return;
  // The queue screen counts scans from local mode, so their successes need no screen of their own.
  // Every other outcome stays on the desktop until it is drawn: never acknowledge a deferred result
  // or skip an older one just because the next tube is being scanned.
  const bool fromLocalMode = eventIdPrecedes(response.result.eventId, localModeSequenceEnd_);
  const bool counted = fromLocalMode && response.result.status == "completed";
  if (counted || (state_ == State::Idle && display_.showResult(response.result, fromLocalMode))) {
    pendingResultAck_ = response.result.resultId;
    if (response.pendingCount < 0 && pending) outbox_.acceptPrefix(0, pending - 1);
    lastSyncAttempt_ = 0;
  }
}

}  // namespace inventatory_scan
