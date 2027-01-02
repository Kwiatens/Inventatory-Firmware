// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// What the scanner and the PC tell each other: waiting scans and their results, the name of a scanned part, and label
// prints. It decides when to ask, reads the answer, and takes scans off the queue. It knows nothing about screens or
// keys: takeNews() says what an answer changed, and the app shows it. Only for core 1.
#pragma once

#include "InventatoryScanBlockedHead.h"
#include "InventatoryScanSync.h"
#include "net/pc_link.h"
#include "storage/outbox_store.h"

#include <Arduino.h>

namespace inventatory_scan {

class PcSync {
 public:
  enum class Lookup : uint8_t { None, Found, NotFound, Unavailable };
  enum class Print : uint8_t { None, Printed, Failed, NoReply };

  struct News {
    // False when the PC did not answer, refused, or sent something unreadable. Then only `print` may be set.
    bool answered = false;
    bool firmwareOffer = false;
    Lookup lookup = Lookup::None;
    String partName;
    // How the label print ended, and what the PC says about it.
    Print print = Print::None;
    String printMessage;
    // The PC sends a result again until it is acknowledged.
    bool hasResult = false;
    SyncResult result;
  };

  struct QuickLabels {
    String texts[kQuickLabelPresetLimit];
    std::size_t count = 0;
    uint32_t revision = 0;
    // False until the PC has answered since refreshQuickLabels().
    bool received = false;
    // An older PC does not know them.
    bool supported = false;
  };

  PcSync(PcLink& link, OutboxStore& outbox) : link_(link), outbox_(outbox) {}

  // On every pass of the loop, also in standby and during an update, and after every answer. While the PC is gone, all
  // scans up to now count as made without it.
  void noteOfflineScans();
  // Both once per pass, in this order, when the network is free. The PC logs `mode`.
  bool takeNews(News& news);
  void sendWhenDue(const char* mode, bool labelsOnScreen);
  // Without waiting for the next turn.
  void sendSoon() { lastSentAt_ = 0; }
  // Standby: the PC counts as gone until it answers again.
  void goOffline() { pcOnline_ = false; }

  bool pcOnline() const { return pcOnline_; }
  // Something still has to go to the PC or come back.
  bool busy() const { return moreToSend() || lookupOpen(); }
  // The PC keeps refusing the oldest scan. Only the user can decide to delete it.
  bool oldestRefused() const { return refusals_.blocked(); }
  // The queue does not get shorter: refused, or the flash did not take the change.
  bool blocked() const { return oldestRefused() || acceptFailed_; }
  bool discardOldest();

  // Asks for the name of the part. News brings it.
  void startLookup(const String& code);
  void endLookup();
  bool lookupOpen() const { return lookupId_.length() > 0; }

  // Made while the PC was gone, so the user has not waited for its result.
  bool madeOffline(const SyncResult& result) const { return eventIdPrecedes(result.eventId, offlineSequenceEnd_); }
  // The user has seen it, or does not need to.
  void acknowledge(const SyncResult& result);

  const QuickLabels& quickLabels() const { return labels_; }
  void refreshQuickLabels();
  // Counts from 1, as the PC does. False for a label that is not in the list.
  bool canPrint(uint8_t label) const;
  void startPrint(uint8_t label);
  void cancelPrint() { print_ = QuickLabelPrintRequest{}; }

 private:
  bool moreToSend() const;
  void useDeviceIdOfQueue();
  std::size_t readOldestScans(DeviceEventRecord* events) const;
  void noteNoAnswer(const PcLink::Answer& answer, News& news);
  void noteRefusal();
  void readLabels(SyncResponse& response);
  void readPrint(const SyncResponse& response, News& news);
  bool takeAcceptedScans(const SyncResponse& response);
  void readLookup(const SyncResponse& response, News& news);

  PcLink& link_;
  OutboxStore& outbox_;

  bool pcOnline_ = false;
  // 0 sends at once.
  unsigned long lastSentAt_ = 0;
  // Requests in a row without an answer. Stops at kQuickTries.
  uint8_t unanswered_ = 0;
  // How many more times it asks for the result of a new scan without the usual pause.
  uint8_t resultTries_ = 0;
  uint32_t requestSequence_ = 1;
  // The oldest scan of the last request. A refusal counts only while it is still the oldest.
  String sentOldestId_;
  BlockedHeadTracker refusals_;
  bool acceptFailed_ = false;
  // Scans numbered below this were made without the PC.
  uint32_t offlineSequenceEnd_ = 0;
  // Goes out with the next request.
  String acknowledgedResultId_;
  // Older PCs do not say how many results they still hold.
  bool pcCountsResults_ = true;

  String lookupId_;
  String lookupCode_;
  uint32_t lookupSequence_ = 1;
  // Answers that did not mention the lookup.
  uint8_t lookupMisses_ = 0;

  QuickLabels labels_;
  // Without an id there is none.
  QuickLabelPrintRequest print_;
  // When the print was asked for or the PC last spoke of it.
  unsigned long printHeardAt_ = 0;
  // Random per boot. The PC answers a known request id from its memory, so an id must not come back after a restart.
  uint32_t bootNonce_ = 0;
};

}  // namespace inventatory_scan
