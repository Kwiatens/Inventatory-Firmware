// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "net/pc_sync.h"

#include "config/config.h"
#include "config/version.h"
#include "log/device_log.h"

#include <utility>

namespace inventatory_scan {

namespace {

constexpr unsigned long kBusyIntervalMs = 1000UL;
constexpr unsigned long kIdleIntervalMs = 5000UL;
// Inventatory books a scan up to 0.1 s after it has accepted it, so the result is never in the same answer. The user is
// looking at the screen, so the first few times the scanner asks for it sooner.
constexpr unsigned long kResultIntervalMs = 250UL;
constexpr uint8_t kResultTries = 3;
// Bad Wi-Fi can lose everything for a few seconds. After these tries the PC is probably off, and every further one
// costs battery.
constexpr uint8_t kQuickTries = 5;
// Has to be longer than ENDPOINT_RESOLVE_RETRY_INTERVAL_MS, or only every second try looks for the PC.
constexpr unsigned long kPcOffIntervalMs = 6000UL;
static_assert(kPcOffIntervalMs > ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
// The user waits in front of "Printing" this long when the PC is gone, and a PC that is back sooner still says how the
// print ended.
constexpr unsigned long kPrintRetryWindowMs = 10000UL;
// The first answer can belong to a request from before the scan. A PC that says nothing three times does not know lookups.
constexpr uint8_t kLookupMissLimit = 3;

}  // namespace

void PcSync::noteOfflineScans() {
  if (!pcOnline_ || !link_.wifiConnected()) offlineSequenceEnd_ = outbox_.nextSequence();
}

bool PcSync::moreToSend() const {
  return !outbox_.empty() || outbox_.desktopPending() || acknowledgedResultId_.length() > 0 ||
         print_.requestId.length() > 0;
}

void PcSync::sendWhenDue(const char* mode, bool labelsOnScreen) {
  if (!link_.wifiConnected()) {
    pcOnline_ = false;
    return;
  }
  // Also after every pause: the task joins again.
  if (link_.takeWifiJoined()) {
    unanswered_ = 0;
    sendSoon();
  }
  const bool hurry = unanswered_ > 0 || moreToSend() || (labelsOnScreen && !labels_.received);
  // The user waits in front of a print, and it ends with the next failed request.
  const bool pcIsOff = unanswered_ >= kQuickTries && print_.requestId.length() == 0;
  const bool resultIsNear = resultTries_ > 0 && outbox_.desktopPending();
  const unsigned long interval = pcIsOff        ? kPcOffIntervalMs
                                 : resultIsNear ? kResultIntervalMs
                                 : hurry        ? kBusyIntervalMs
                                                : kIdleIntervalMs;
  if (link_.requestOpen() || (lastSentAt_ != 0 && millis() - lastSentAt_ < interval)) return;
  if (outbox_.loaded() && outbox_.deviceId() != link_.deviceId()) {
    useDeviceIdOfQueue();
    return;
  }

  DeviceEventRecord events[kSyncBatchSize];
  std::size_t eventCount = readOldestScans(events);
  // After a flash failure the waiting scans look missing until the queue is read again. An unreadable queue waits
  // for the repair instead.
  const bool scansMayWait = !outbox_.loaded() || !outbox_.empty();
  if (eventCount == 0 && scansMayWait && !outbox_.unreadable() && outbox_.reload()) {
    eventCount = readOldestScans(events);
  }
  sentOldestId_ = eventCount > 0 ? events[0].eventId : String();

  // After a restored backup the PC holds back every scan until the scanner reports none waiting. A queue that
  // is not loaded may still hold scans that go out later.
  const std::size_t waiting = outbox_.loaded() ? outbox_.size() : 1U;
  const auto requestId = link_.deviceId() + String("-sync-") + String(requestSequence_++);
  const auto payload =
      buildSyncRequestJson(requestId, link_.deviceId(), kFirmwareVersion, mode, link_.wifiSignal(), waiting, events,
                           eventCount, &acknowledgedResultId_, acknowledgedResultId_.length() > 0 ? 1U : 0U, lookupId_,
                           lookupCode_, print_.requestId.length() > 0 ? &print_ : nullptr);
  if (!link_.send(requestId, payload)) return;
  lastSentAt_ = millis();
  if (resultTries_ > 0) --resultTries_;
}

// The queue can load late, after a repair or a flash failure. Its scans keep the id they were made under, and the PC
// takes them only from a scanner with that name. No request is open now, so the network pauses at once.
void PcSync::useDeviceIdOfQueue() {
  if (!link_.pauseAndWait()) return;
  link_.setDeviceId(outbox_.deviceId());
  link_.resume();
}

std::size_t PcSync::readOldestScans(DeviceEventRecord* events) const {
  std::size_t count = 0;
  while (count < kSyncBatchSize && outbox_.peek(count, events[count])) ++count;
  return count;
}

bool PcSync::takeNews(News& news) {
  PcLink::Answer answer;
  if (!link_.takeAnswer(answer)) return false;
  unanswered_ = answer.received ? 0 : static_cast<uint8_t>(min<int>(unanswered_ + 1, kQuickTries));

  if (!answer.received || answer.status != 200) {
    noteNoAnswer(answer, news);
    return true;
  }
  auto response = parseSyncResponseJson(answer.body);
  if (!response.valid || response.requestId != answer.requestId) {
    pcOnline_ = false;
    deviceLog.println("Invalid protocol v1 sync response.");
    // It was signed, so the PC sent it, and will again. Counted, or the queue would stall without a word.
    noteRefusal();
    return true;
  }

  prepareSyncResponseForDisplay(response);
  pcOnline_ = true;
  acknowledgedResultId_.clear();
  news.answered = true;
  news.firmwareOffer = response.firmwareOffer;
  readLabels(response);
  readPrint(response, news);
  if (!takeAcceptedScans(response)) return true;
  readLookup(response, news);
  news.hasResult = response.hasResult;
  news.result = std::move(response.result);
  return true;
}

void PcSync::noteNoAnswer(const PcLink::Answer& answer, News& news) {
  pcOnline_ = false;
  deviceLog.print("POST /api/v1/device/sync failed, status ");
  deviceLog.println(answer.status);
  // The label may be printed although no answer came. Asking again with the same id is safe, because the PC keeps the
  // result. A PC that answers with a 5xx is there, so that never ends the wait.
  const bool serverFailed = answer.received && answer.status >= 500 && answer.status <= 599;
  if (print_.requestId.length() > 0 && !serverFailed && millis() - printHeardAt_ >= kPrintRetryWindowMs) {
    cancelPrint();
    news.print = Print::NoReply;
  }
  // A PC that keeps failing counts like one that refuses, so the user sees it.
  if (answer.received && answer.status >= 400 && answer.status <= 599) noteRefusal();
}

void PcSync::noteRefusal() {
  DeviceEventRecord oldest;
  if (!outbox_.empty() && outbox_.peek(0, oldest) && oldest.eventId == sentOldestId_) refusals_.recordRefusal();
}

void PcSync::readLabels(SyncResponse& response) {
  labels_.received = true;
  labels_.supported = response.hasQuickLabels;
  if (!response.hasQuickLabels) return;
  labels_.count = response.quickLabelPresetCount;
  labels_.revision = response.quickLabelRevision;
  for (std::size_t i = 0; i < labels_.count; ++i) labels_.texts[i] = std::move(response.quickLabelPresets[i]);
}

void PcSync::readPrint(const SyncResponse& response, News& news) {
  if (!response.hasQuickLabelPrintResult || response.quickLabelPrintRequestId != print_.requestId) return;
  printHeardAt_ = millis();
  if (response.quickLabelPrintStatus == "pending") return;
  cancelPrint();
  news.print = response.quickLabelPrintStatus == "completed" ? Print::Printed : Print::Failed;
  news.printMessage = response.quickLabelPrintMessage.length() > 0 ? response.quickLabelPrintMessage
                                                                    : response.quickLabelPrintCode;
}

// Only from the oldest on without a gap, so scans stay in order. False when the flash did not take it. The scans are
// then sent again, and the PC knows their ids.
bool PcSync::takeAcceptedScans(const SyncResponse& response) {
  const auto accepted = [&](const String& eventId) {
    for (std::size_t i = 0; i < response.acceptedCount; ++i) {
      if (response.acceptedEventIds[i] == eventId) return true;
    }
    return false;
  };
  std::size_t taken = 0;
  DeviceEventRecord scan;
  while (taken < response.acceptedCount && outbox_.peek(taken, scan) && accepted(scan.eventId)) ++taken;

  pcCountsResults_ = response.pendingCount >= 0;
  const auto results = pcCountsResults_ ? static_cast<uint16_t>(response.pendingCount)
                                        : static_cast<uint16_t>(min(65535U, static_cast<unsigned>(
                                                                                outbox_.desktopPending() + taken)));
  if (!outbox_.acceptPrefix(taken, results)) {
    acceptFailed_ = true;
    return false;
  }
  // With more scans behind them, nobody waits for the result of these.
  if (taken > 0 && outbox_.empty()) resultTries_ = kResultTries;
  if (taken > 0 || outbox_.empty()) {
    refusals_.recordProgress();
    acceptFailed_ = false;
  } else {
    noteRefusal();
  }
  return true;
}

bool PcSync::discardOldest() {
  if (!outbox_.pop()) return false;
  refusals_.recordProgress();
  acceptFailed_ = false;
  return true;
}

void PcSync::startLookup(const String& code) {
  lookupCode_ = code;
  lookupId_ = link_.deviceId() + String("-lookup-") + String(lookupSequence_++);
  lookupMisses_ = 0;
  sendSoon();
}

void PcSync::endLookup() {
  lookupId_.clear();
  lookupCode_.clear();
  lookupMisses_ = 0;
}

void PcSync::readLookup(const SyncResponse& response, News& news) {
  if (!lookupOpen()) return;
  if (!isCurrentLookupResult(response, lookupId_)) {
    if (++lookupMisses_ < kLookupMissLimit) return;
    news.lookup = Lookup::Unavailable;
  } else if (response.lookupStatus == "found" && response.lookupItemName.length() > 0) {
    news.lookup = Lookup::Found;
    news.partName = response.lookupItemName;
    if (response.lookupPurposeLabel.length() > 0) news.partName += " | " + response.lookupPurposeLabel;
  } else if (response.lookupStatus == "not_found") {
    news.lookup = Lookup::NotFound;
  } else if (response.lookupStatus == "unavailable") {
    news.lookup = Lookup::Unavailable;
  } else {
    // Found, but without a name. The next answer may have it.
    lookupMisses_ = 0;
    return;
  }
  endLookup();
}

void PcSync::acknowledge(const SyncResult& result) {
  acknowledgedResultId_ = result.resultId;
  const auto results = outbox_.desktopPending();
  if (!pcCountsResults_ && results > 0) outbox_.acceptPrefix(0, results - 1);
  sendSoon();
}

void PcSync::refreshQuickLabels() {
  labels_.received = false;
  labels_.supported = false;
  sendSoon();
}

bool PcSync::canPrint(uint8_t label) const {
  return labels_.received && labels_.supported && label >= 1 && label <= labels_.count && labels_.revision != 0;
}

void PcSync::startPrint(uint8_t label) {
  // Drawn late on purpose: esp_random() is only random once Wi-Fi runs.
  while (bootNonce_ == 0) bootNonce_ = esp_random() & 0xFFFFFFUL;
  print_.requestId = link_.deviceId() + String("-label-") + String(bootNonce_, HEX) + String("-") +
                     String(requestSequence_++);
  print_.presetIndex = label;
  print_.revision = labels_.revision;
  printHeardAt_ = millis();
  sendSoon();
}

}  // namespace inventatory_scan
