// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#pragma once

#include "InventatoryScanCore.h"
#include "net/pc_search.h"
#include "storage/outbox_store.h"

#include <Arduino.h>
#include <WiFi.h>

namespace inventatory_scan {

class SetupStateStore;

struct InventatoryClientConfig {
  String deviceId;
  String token;
  SetupStateStore* transportCounterStore = nullptr;
  String fallbackHost;
  uint16_t fallbackPort = 0;
};

class InventatoryClient {
 public:
  bool begin(const InventatoryClientConfig& config);
  void end();

  bool connected();
  bool postSync(const String& payload, int& httpStatus, String& responseBody);
  // A firmware update request (docs/ota-protocol.md): the same authenticated exchange as sync. The body may hold any
  // byte, NUL included.
  bool postFirmware(const char* path, const String& body, int& httpStatus, String& responseBody);
  // Why the last exchange gave no authenticated answer, for the device log. Empty after an answer.
  const char* lastFailure() const { return lastFailure_; }

 private:
  // True when it knows a PC. Searches for one at most every ENDPOINT_RESOLVE_RETRY_INTERVAL_MS.
  bool findEndpoint();
  bool useFallback();
  void useNextAddress();
  void dropWrongPc();
  void noteFailedExchange();
  bool connectToEndpoint();
  bool sendJson(const char* path, const String& body, int& httpStatus, String& responseBody);
  // Sets wrongPc when the answer is not signed with the token of this pairing.
  bool readResponse(int& httpStatus, String& responseBody, uint64_t counter, bool& wrongPc);

  InventatoryClientConfig config_;
  WiFiClient client_;
  // The addresses to try. Once the PC has signed an answer, only that one is left.
  std::vector<PcEndpoint> endpoints_;
  std::size_t current_ = 0;
  // How many of them were tried since the last answer.
  std::size_t tried_ = 0;
  // True until the PC has signed an answer. If it never does, the next search looks for all PCs and not for the first.
  bool searchAll_ = false;
  bool mdnsStarted_ = false;
  // 0 searches at once.
  unsigned long searchedAt_ = 0;
  // Exchanges in a row with these endpoints that gave no authenticated response.
  uint8_t failedExchanges_ = 0;
  const char* lastFailure_ = "";
};

}  // namespace inventatory_scan
