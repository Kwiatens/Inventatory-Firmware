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
  void noteFailedExchange();
  bool connectToEndpoint();
  bool sendJson(const char* path, const String& body, int& httpStatus, String& responseBody);
  bool readResponse(int& httpStatus, String& responseBody, uint64_t counter);

  InventatoryClientConfig config_;
  WiFiClient client_;
  PcEndpoint endpoint_;
  bool endpointValid_ = false;
  // True until the PC has signed an answer. If it never does, the next search goes on to another one.
  bool wrongPc_ = false;
  bool mdnsStarted_ = false;
  // 0 searches at once.
  unsigned long searchedAt_ = 0;
  // Exchanges in a row with the current endpoint that gave no authenticated response.
  uint8_t failedExchanges_ = 0;
  const char* lastFailure_ = "";
};

}  // namespace inventatory_scan
