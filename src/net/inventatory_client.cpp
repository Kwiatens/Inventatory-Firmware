// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "net/inventatory_client.h"

#include "InventatoryScanCore.h"
#include "InventatoryScanHttp.h"
#include "InventatoryScanSecurity.h"
#include "config/config.h"
#include "config/version.h"
#include "setup/setup_state_store.h"
#include "log/device_log.h"

#include <ESPmDNS.h>
#include <WiFi.h>

namespace inventatory_scan {

namespace {

// Inventatory itself waits up to 3 s for its database before it answers.
constexpr unsigned long kAnswerTimeoutMs = 4000U;
// In milliseconds. WiFiClient::setTimeout() takes seconds on this core.
// Bad Wi-Fi loses packets, and the network stack needs a second to notice. A new try is faster.
constexpr int32_t kTcpConnectTimeoutMs = 500;
constexpr int kConnectTries = 3;
// Any host can answer mDNS. After this many exchanges in a row without an answer it searches again, so a host that
// won one answer does not keep the device.
constexpr uint8_t kMaxFailedExchanges = 3;
constexpr std::size_t kRequestHeaderBytes = 400;

// A sleeping Wi-Fi misses a packet now and then, and each one costs half a second or more.
class AwakeWifi {
 public:
  AwakeWifi() { WiFi.setSleep(false); }
  ~AwakeWifi() { WiFi.setSleep(true); }
};

// Reads a header that may appear at most once; a repeat is refused. An absent header leaves
// the value empty and still succeeds.
bool uniqueHeaderValue(const String& headers, const char* name, String& value) {
  const auto wanted = String(name);
  bool found = false;
  value = String();
  int lineStart = 0;
  while (lineStart < static_cast<int>(headers.length())) {
    const auto lineEnd = headers.indexOf("\r\n", lineStart);
    const auto line = headers.substring(lineStart, lineEnd < 0 ? headers.length() : lineEnd);
    const auto separator = line.indexOf(':');
    if (separator > 0 && line.substring(0, separator).equalsIgnoreCase(wanted)) {
      if (found) return false;
      found = true;
      value = line.substring(separator + 1);
      value.trim();
    }
    if (lineEnd < 0) break;
    lineStart = lineEnd + 2;
  }
  return true;
}

bool parseContentLength(const String& value, std::size_t& length) {
  if (value.length() == 0) return false;
  std::size_t parsed = 0;
  for (std::size_t index = 0; index < value.length(); ++index) {
    const char ch = value[index];
    if (ch < '0' || ch > '9') return false;
    const auto digit = static_cast<std::size_t>(ch - '0');
    if (parsed > (kMaxHttpBodyBytes - digit) / 10U) return false;
    parsed = parsed * 10U + digit;
  }
  length = parsed;
  return true;
}

}  // namespace

bool InventatoryClient::begin(const InventatoryClientConfig& config) {
  // It keeps the PC, which is still where it was before a standby.
  config_ = config;
  mdnsStarted_ = false;
  searchedAt_ = 0;
  failedExchanges_ = 0;

  if (config_.deviceId.length() == 0 || !isValidTransportToken(config_.token) ||
      config_.transportCounterStore == nullptr) {
    return false;
  }

  WiFi.mode(WIFI_STA);
  WiFi.setAutoConnect(false);
  WiFi.setAutoReconnect(false);
  WiFi.persistent(false);
  // Only an exchange with the PC wakes it. Awake it drains the battery, and its current can disturb the display and the
  // module, which hang on the same regulator.
  WiFi.setSleep(true);
  return true;
}

void InventatoryClient::end() {
  client_.stop();
}

bool InventatoryClient::connected() {
  return WiFi.status() == WL_CONNECTED;
}

bool InventatoryClient::findEndpoint() {
  if (!connected()) return false;
  if (!endpoints_.empty()) return true;
  const unsigned long now = millis();
  if (searchedAt_ != 0 && now - searchedAt_ < ENDPOINT_RESOLVE_RETRY_INTERVAL_MS) return false;
  searchedAt_ = now;

  if (!mdnsStarted_) {
    mdnsStarted_ = MDNS.begin(config_.deviceId.c_str());
    if (!mdnsStarted_) deviceLog.println("Inventatory endpoint: failed to start mDNS client");
  }
  current_ = 0;
  tried_ = 0;
  failedExchanges_ = 0;
  endpoints_ = searchAll_ ? findAllPcs() : findFirstPc();
  if (!endpoints_.empty()) {
    // If the first PC is somebody else's, the search for the others can start at once.
    if (!searchAll_) searchedAt_ = 0;
    searchAll_ = true;
  } else if (!useFallback()) {
    deviceLog.println("Inventatory endpoint: no PC found");
    return false;
  }
  for (const auto& endpoint : endpoints_) {
    deviceLog.print("Inventatory endpoint: found ");
    deviceLog.print(endpoint.ip);
    deviceLog.print(':');
    deviceLog.println(endpoint.port);
  }
  return true;
}

bool InventatoryClient::useFallback() {
  if (config_.fallbackPort == 0U || config_.fallbackHost.length() == 0) return false;
  PcEndpoint endpoint;
  if (!WiFi.hostByName(config_.fallbackHost.c_str(), endpoint.ip)) {
    deviceLog.print("Inventatory endpoint: could not resolve fallback host ");
    deviceLog.println(config_.fallbackHost.c_str());
    return false;
  }
  endpoint.port = config_.fallbackPort;
  endpoint.name = config_.fallbackHost;
  endpoints_.push_back(endpoint);
  return true;
}

void InventatoryClient::useNextAddress() {
  current_ = (current_ + 1U) % endpoints_.size();
  ++tried_;
}

void InventatoryClient::dropWrongPc() {
  endpoints_.erase(endpoints_.begin() + static_cast<std::ptrdiff_t>(current_));
  if (current_ >= endpoints_.size()) current_ = 0;
  failedExchanges_ = 0;
}

void InventatoryClient::noteFailedExchange() {
  ++failedExchanges_;
  if (failedExchanges_ < kMaxFailedExchanges || tried_ < endpoints_.size()) return;
  deviceLog.println("Inventatory endpoint: no authenticated response; asking mDNS again");
  endpoints_.clear();
}

bool InventatoryClient::connectToEndpoint() {
  for (int tries = 0; tries < kConnectTries; ++tries) {
    client_.stop();
    if (client_.connect(endpoints_[current_].ip, endpoints_[current_].port, kTcpConnectTimeoutMs)) {
      // Needs a live socket; setting it in begin() logs a harmless EBADF warning on a fresh boot.
      client_.setNoDelay(true);
      return true;
    }
    useNextAddress();
  }
  lastFailure_ = "TCP connect failed";
  noteFailedExchange();
  return false;
}

bool InventatoryClient::sendJson(const char* path, const String& body, int& httpStatus, String& responseBody) {
  httpStatus = 0;
  responseBody.clear();
  lastFailure_ = "";
  if (!findEndpoint()) {
    lastFailure_ = "no endpoint";
    return false;
  }
  // After the search, which takes 3 s and repeats as long as the PC is off.
  const AwakeWifi awake;
  if (!connectToEndpoint()) return false;

  uint64_t counter = 0;
  if (!config_.transportCounterStore->reserveTransportCounter(counter)) {
    client_.stop();
    lastFailure_ = "no transport counter";
    deviceLog.println("Inventatory endpoint: could not reserve a transport counter");
    return false;
  }
  const auto mac = deviceRequestMac(config_.token, "POST", path, config_.deviceId, counter, body);
  if (mac.length() != 64) {
    client_.stop();
    lastFailure_ = "no request MAC";
    return false;
  }

  const PcEndpoint& endpoint = endpoints_[current_];
  const String hostHeader = endpoint.name.length() > 0 ? endpoint.name : endpoint.ip.toString();
  // In one piece, because every write is a packet of its own on the air.
  String request;
  request.reserve(kRequestHeaderBytes + body.length());
  request += String("POST ") + path + " HTTP/1.1\r\n";
  request += "Host: " + hostHeader + ":" + String(endpoint.port) + "\r\n";
  request += String("User-Agent: Inventatory-Scanner-R1/") + kFirmwareVersion + "\r\n";
  request += "X-Inventatory-Protocol: " + String(kInventatoryScanProtocolVersion) + "\r\n";
  request += "X-Inventatory-Device: " + config_.deviceId + "\r\n";
  request += "X-Inventatory-Counter: " + String(static_cast<unsigned long long>(counter)) + "\r\n";
  request += "X-Inventatory-Mac: " + mac + "\r\n";
  request += "Content-Type: application/json\r\n";
  request += "Content-Length: " + String(static_cast<unsigned>(body.length())) + "\r\n";
  request += "Connection: close\r\n\r\n";
  request += body;
  // A short write leaves the server waiting for the rest of the body, so no reply can come. Stop here.
  const auto length = request.length();
  const bool sent = client_.write(reinterpret_cast<const uint8_t*>(request.c_str()), length) == length;
  if (!sent) {
    client_.stop();
    lastFailure_ = "request cut short";
  }
  bool wrongPc = false;
  const bool authenticated = sent && readResponse(httpStatus, responseBody, counter, wrongPc);
  if (authenticated) {
    if (endpoints_.size() > 1U) endpoints_ = {endpoint};
    current_ = 0;
    tried_ = 0;
    failedExchanges_ = 0;
    searchAll_ = false;
  } else if (wrongPc) {
    dropWrongPc();
  } else {
    useNextAddress();
    noteFailedExchange();
  }
  return authenticated;
}

bool InventatoryClient::readResponse(int& httpStatus, String& responseBody, uint64_t counter, bool& wrongPc) {
  httpStatus = 0;
  responseBody.clear();
  String response;
  // Reserve the largest permitted response once, rather than growing it while the body arrives.
  response.reserve(kMaxHttpResponseBytes);
  int headerEnd = -1;
  std::size_t wholeLength = SIZE_MAX;
  const auto started = millis();
  while (millis() - started < kAnswerTimeoutMs) {
    while (client_.available() > 0) {
      const int raw = client_.read();
      if (raw < 0) {
        break;
      }
      if (!httpResponseAppendAllowed(response.length())) {
        client_.stop();
        lastFailure_ = "response too large";
        return false;
      }
      response += static_cast<char>(raw);
      if (headerEnd < 0) {
        // NUL is refused in the header: C-string calls stop there and could hide a later header line.
        if (raw == 0) {
          client_.stop();
          lastFailure_ = "NUL in header";
          return false;
        }
        // The header ends at the first CR LF CR LF; only the newest four bytes need checking.
        const auto length = response.length();
        if (length >= 4U && response[length - 1U] == '\n' && response[length - 2U] == '\r' &&
            response[length - 3U] == '\n' && response[length - 4U] == '\r') {
          headerEnd = static_cast<int>(length - 4U);
          String bodyLength;
          std::size_t parsed = 0;
          if (uniqueHeaderValue(response, "Content-Length", bodyLength) && parseContentLength(bodyLength, parsed)) {
            wholeLength = length + parsed;
          }
        } else if (length > kMaxHttpHeaderBytes + 4U) {
          // A header may be kMaxHttpHeaderBytes plus the blank line; a longer one is refused early.
          // The exact size is checked again below.
          client_.stop();
          lastFailure_ = "header too large";
          return false;
        }
      }
    }
    // The PC hangs up after its answer, but that packet can get lost.
    if (response.length() >= wholeLength || (!client_.connected() && client_.available() == 0)) break;
    delay(1);
  }

  client_.stop();
  const bool timedOut = millis() - started >= kAnswerTimeoutMs;

  if (headerEnd < 0) {
    lastFailure_ = timedOut ? "no answer in time" : "connection closed before the header";
    return false;
  }
  if (!httpHeaderWithinLimit(static_cast<std::size_t>(headerEnd))) {
    lastFailure_ = "header too large";
    return false;
  }
  const auto firstLineEnd = response.indexOf("\r\n");
  const auto statusLine = response.substring(0, firstLineEnd > 0 ? firstLineEnd : response.length());
  // The status line is unauthenticated until the MAC check passes; only then does it reach httpStatus.
  int parsedStatus = 0;
  if (statusLine.startsWith("HTTP/")) {
    const auto firstSpace = statusLine.indexOf(' ');
    const auto secondSpace = firstSpace < 0 ? -1 : statusLine.indexOf(' ', firstSpace + 1);
    if (firstSpace > 0) {
      const auto statusText = statusLine.substring(firstSpace + 1, secondSpace > firstSpace ? secondSpace : statusLine.length());
      parsedStatus = statusText.toInt();
    }
  }
  const auto headers = response.substring(0, headerEnd);
  String transferEncoding;
  String contentLengthText;
  String responseCounter;
  String responseMac;
  String protocolVersion;
  if (!uniqueHeaderValue(headers, "Transfer-Encoding", transferEncoding) || transferEncoding.length() > 0 ||
      !uniqueHeaderValue(headers, "Content-Length", contentLengthText) ||
      !uniqueHeaderValue(headers, "X-Inventatory-Counter", responseCounter) ||
      !uniqueHeaderValue(headers, "X-Inventatory-Mac", responseMac) ||
      !uniqueHeaderValue(headers, "X-Inventatory-Protocol", protocolVersion)) {
    lastFailure_ = "bad headers";
    return false;
  }
  std::size_t contentLength = 0;
  if (!parseContentLength(contentLengthText, contentLength) ||
      !httpBodyWithinLimit(contentLength) ||
      response.length() != static_cast<std::size_t>(headerEnd + 4) + contentLength) {
    lastFailure_ = timedOut ? "no answer in time" : "body cut short or too long";
    return false;
  }
  // Copy by declared length: a C-string copy would stop at NUL and authenticate a truncated body.
  responseBody.reserve(contentLength);
  for (std::size_t index = 0; index < contentLength; ++index) {
    responseBody += response[static_cast<unsigned int>(headerEnd + 4) + static_cast<unsigned int>(index)];
  }
  if (protocolVersion != String(kInventatoryScanProtocolVersion) ||
      responseCounter != String(counter) ||
      !transportMacMatches(deviceResponseMac(config_.token, counter, parsedStatus, responseBody), responseMac)) {
    httpStatus = 0;
    responseBody.clear();
    lastFailure_ = "reply MAC or counter wrong";
    wrongPc = true;
    return false;
  }
  if (parsedStatus < 100) {
    responseBody.clear();
    lastFailure_ = "bad status line";
    return false;
  }
  httpStatus = parsedStatus;
  return true;
}

bool InventatoryClient::postSync(const String& payload, int& httpStatus, String& responseBody) {
  return sendJson("/api/v1/device/sync", payload, httpStatus, responseBody);
}

bool InventatoryClient::postFirmware(const char* path, const String& body, int& httpStatus, String& responseBody) {
  return sendJson(path, body, httpStatus, responseBody);
}

}  // namespace inventatory_scan
