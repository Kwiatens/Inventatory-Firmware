// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Response framing for the sync client, run against the real client with a scripted server.
// Transport v1 limits: bounded header and body, exact Content-Length,
// no chunked encoding, single framing headers, MAC over status and body; refusals give status 0.
#include <unity.h>

#include <cstdlib>
#include <cstring>
#include <string>

#include "InventatoryScanHttp.h"
#include "InventatoryScanSecurity.h"
#include "config/config.h"
#include "net/inventatory_client.h"
#include "setup/setup_state_store.h"
#include "hostnet.h"

using namespace inventatory_scan;

void runHostClientFramingTests();

void test_client_accepts_a_signed_response();
void test_client_reports_a_signed_status_other_than_200();
void test_client_authenticates_a_body_with_a_nul_byte_by_its_full_length();
void test_client_refuses_a_repeated_content_length();
void test_client_refuses_a_repeated_mac_header();
void test_client_refuses_chunked_transfer_encoding();
void test_client_refuses_a_nul_byte_in_the_header_block();
void test_client_accepts_a_header_block_of_exactly_the_limit();
void test_client_refuses_a_header_block_one_byte_over_the_limit();
void test_client_accepts_a_body_of_exactly_the_limit();
void test_client_requires_content_length_to_match_the_body();
void test_client_refuses_a_wrong_mac();
void test_client_binds_the_status_into_the_mac();
void test_client_requires_the_request_counter_to_be_echoed();
void test_client_requires_protocol_version_one();
void test_client_refuses_a_header_block_over_the_limit();
void test_client_refuses_a_body_over_the_limit();
void test_client_refuses_a_response_without_a_blank_line();
void test_client_refuses_a_status_line_without_http();
void test_client_times_out_on_a_silent_server();
void test_client_refuses_when_no_server_is_found();
void test_client_refuses_when_the_connection_fails();
void test_client_looks_for_the_pc_again_after_three_failed_connections();
void test_client_refuses_when_wifi_is_down();
void test_client_gives_every_request_a_higher_counter();
void test_client_connects_with_a_millisecond_timeout();
void test_client_connects_again_after_a_lost_packet();
void test_client_waits_for_the_second_packet_of_an_answer();
void test_client_does_not_wait_for_the_pc_to_hang_up();
void test_client_asks_mdns_again_when_the_pc_is_wrong_or_silent();
void test_client_firmware_request_carries_a_full_binary_chunk();
void test_client_gives_up_on_a_silent_server();
void test_client_does_not_wait_for_an_answer_to_a_cut_request();
void test_client_keeps_an_unsafe_host_name_out_of_the_request();

namespace {

const char kToken[] = "000102030405060708090a0b0c0d0e0f101112131415161718191a1b1c1d1e1f";
const char kDeviceId[] = "Inventatory-SCANNER-R1";

// Keeps NUL bytes, which String(const char*) would truncate.
String toFirmwareString(const std::string& text) {
  String out;
  for (const char ch : text) out += ch;
  return out;
}

std::string toStd(const String& text) {
  std::string out;
  for (std::size_t index = 0; index < text.length(); ++index) out += text[static_cast<unsigned int>(index)];
  return out;
}

std::string counterOf(const std::string& request) {
  const std::string key = "X-Inventatory-Counter: ";
  const auto start = request.find(key);
  if (start == std::string::npos) return std::string();
  const auto end = request.find('\r', start);
  return request.substr(start + key.size(), end - start - key.size());
}

// Server response for one request. Defaults are a valid response; each test changes one field.
struct ResponseSpec {
  int status = 200;
  std::string body = "{\"ok\":true}";
  int macStatus = 200;           // the status the MAC covers
  std::string macBody;           // the body the MAC covers, when it is not `body`
  std::string extraHeaders;      // raw "Name: value\r\n" lines
  std::string overrideCounter;   // empty: echo the request's counter
  std::string overrideProtocol;  // empty: "1"
  std::string overrideLength;    // empty: the body's real length
  std::string statusLine;        // empty: "HTTP/1.1 <status> OK"
  bool blankLine = true;
  bool repeatLength = false;     // repeat the real Content-Length line, with the same value
  bool repeatMac = false;        // repeat the real X-Inventatory-Mac line, with the same value
};

std::string makeResponse(const std::string& request, const ResponseSpec& spec) {
  const std::string counter = counterOf(request);
  const std::string macBody = spec.macBody.empty() ? spec.body : spec.macBody;
  const uint64_t counterValue = std::strtoull(counter.c_str(), nullptr, 10);
  const String mac = deviceResponseMac(String(kToken), counterValue, spec.macStatus, toFirmwareString(macBody));

  std::string text = spec.statusLine.empty() ? "HTTP/1.1 " + std::to_string(spec.status) + " OK" : spec.statusLine;
  text += "\r\nContent-Type: application/json\r\n";
  text += "Content-Length: " + (spec.overrideLength.empty() ? std::to_string(spec.body.size()) : spec.overrideLength) + "\r\n";
  text += "X-Inventatory-Protocol: " + (spec.overrideProtocol.empty() ? std::string("1") : spec.overrideProtocol) + "\r\n";
  text += "X-Inventatory-Counter: " + (spec.overrideCounter.empty() ? counter : spec.overrideCounter) + "\r\n";
  text += "X-Inventatory-Mac: " + std::string(mac.c_str()) + "\r\n";
  if (spec.repeatLength) text += "Content-Length: " + std::to_string(spec.body.size()) + "\r\n";
  if (spec.repeatMac) text += "X-Inventatory-Mac: " + std::string(mac.c_str()) + "\r\n";
  text += spec.extraHeaders;
  text += "Connection: close\r\n";
  if (spec.blankLine) text += "\r\n";
  text += spec.body;
  return text;
}

// Runs one sync with this response; returns whether the client accepted it.
bool syncWith(const ResponseSpec& spec, int& httpStatus, std::string& body) {
  HostNetwork& net = hostNetwork();
  net.responder = [spec](const std::string& request) { return makeResponse(request, spec); };
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  const bool begun = client.begin(config);
  TEST_ASSERT_TRUE(begun);
  String responseBody;
  const bool ok = client.postSync(String("{\"requestId\":\"r\"}"), httpStatus, responseBody);
  body = toStd(responseBody);
  return ok;
}

// Stores a complete provisioning record, so the transport counter can be reserved.
void provisionTransport() {
  SetupStateStore store;
  TEST_ASSERT_TRUE(store.begin());
  ProvisionedSettings settings;
  settings.wifiSsid = "Shop-Net";
  settings.wifiPassword = "pw";
  settings.deviceToken = kToken;
  TEST_ASSERT_TRUE(store.save(settings));
}

void resetNetwork() {
  resetHostNetwork();
  // The client asks mDNS only once this much time has passed since the last answer, or since boot.
  delay(ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
  provisionTransport();
}

// Does not reset the network, so a condition the caller set is kept.
void expectRefused(const ResponseSpec& spec, const char* name) {
  int httpStatus = -1;
  std::string body;
  const bool ok = syncWith(spec, httpStatus, body);
  TEST_ASSERT_FALSE_MESSAGE(ok, name);
  TEST_ASSERT_EQUAL_INT_MESSAGE(0, httpStatus, name);
  TEST_ASSERT_TRUE_MESSAGE(body.empty(), name);
}

}  // namespace

void test_client_accepts_a_signed_response() {
  resetNetwork();
  int httpStatus = 0;
  std::string body;
  ResponseSpec spec;
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_EQUAL_INT(200, httpStatus);
  TEST_ASSERT_EQUAL_STRING("{\"ok\":true}", body.c_str());
}

void test_client_reports_a_signed_status_other_than_200() {
  // A signed 201 is accepted and reported: the status is bound into the MAC and used.
  resetNetwork();
  ResponseSpec spec;
  spec.status = 201;
  spec.macStatus = 201;
  int httpStatus = 0;
  std::string body;
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_EQUAL_INT(201, httpStatus);
}

void test_client_authenticates_a_body_with_a_nul_byte_by_its_full_length() {
  // Regression: a C-string copy cut the body at the NUL before the MAC check.
  resetNetwork();
  ResponseSpec spec;
  spec.body = std::string("ab") + '\0' + "cd";
  int httpStatus = 0;
  std::string body;
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_EQUAL_INT(200, httpStatus);
  TEST_ASSERT_EQUAL_UINT32(5, body.size());
  TEST_ASSERT_TRUE(body == spec.body);
}

void test_client_refuses_a_repeated_content_length() {
  resetNetwork();
  ResponseSpec spec;
  spec.repeatLength = true;
  expectRefused(spec, "repeated Content-Length");
}

void test_client_refuses_a_repeated_mac_header() {
  resetNetwork();
  ResponseSpec spec;
  spec.repeatMac = true;
  expectRefused(spec, "repeated X-Inventatory-Mac");
}

void test_client_refuses_chunked_transfer_encoding() {
  resetNetwork();
  ResponseSpec spec;
  spec.extraHeaders = "Transfer-Encoding: chunked\r\n";
  expectRefused(spec, "chunked transfer encoding");
}

void test_client_refuses_a_nul_byte_in_the_header_block() {
  resetNetwork();
  // A NUL could hide a later header line from C-string reads on the device.
  ResponseSpec spec;
  spec.extraHeaders = std::string("Server: x") + '\0' + "y\r\nTransfer-Encoding: chunked\r\n";
  expectRefused(spec, "NUL byte in the header block");
}

void test_client_requires_content_length_to_match_the_body() {
  resetNetwork();
  ResponseSpec longer;
  longer.overrideLength = std::to_string(std::string("{\"ok\":true}").size() + 1U);
  expectRefused(longer, "Content-Length longer than the body");

  ResponseSpec shorter;
  shorter.overrideLength = std::to_string(std::string("{\"ok\":true}").size() - 1U);
  expectRefused(shorter, "Content-Length shorter than the body");
}

void test_client_refuses_a_wrong_mac() {
  resetNetwork();
  ResponseSpec spec;
  spec.macBody = "{\"ok\":false}";
  expectRefused(spec, "MAC over a different body");
}

void test_client_binds_the_status_into_the_mac() {
  resetNetwork();
  ResponseSpec spec;
  spec.macStatus = 201;  // the status line still says 200
  expectRefused(spec, "MAC over a different status");
}

void test_client_requires_the_request_counter_to_be_echoed() {
  resetNetwork();
  ResponseSpec spec;
  spec.overrideCounter = "999999999";
  expectRefused(spec, "counter that was not requested");
}

void test_client_requires_protocol_version_one() {
  resetNetwork();
  ResponseSpec spec;
  spec.overrideProtocol = "2";
  expectRefused(spec, "protocol version 2");
}

void test_client_refuses_a_header_block_over_the_limit() {
  resetNetwork();
  ResponseSpec spec;
  spec.extraHeaders = "X-Pad: " + std::string(kMaxHttpHeaderBytes, 'a') + "\r\n";
  expectRefused(spec, "header block over the limit");
}

// Response whose header block (up to the blank line) is exactly headerBytes long.
// Counter 1 is the first counter of a fresh store.
ResponseSpec headerBlockSpec(std::size_t headerBytes) {
  // The first number of a new pairing.
  const std::string probe = makeResponse("X-Inventatory-Counter: 1048577\r\n", ResponseSpec());
  const std::size_t baseHeader = probe.find("\r\n\r\n");
  const std::string padName = "X-Pad: ";
  const std::size_t fixed = padName.size() + 2U;  // CRLF
  ResponseSpec spec;
  spec.extraHeaders = padName + std::string(headerBytes - baseHeader - fixed, 'a') + "\r\n";
  return spec;
}

void test_client_accepts_a_header_block_of_exactly_the_limit() {
  resetNetwork();
  int httpStatus = 0;
  std::string body;
  TEST_ASSERT_TRUE(syncWith(headerBlockSpec(kMaxHttpHeaderBytes), httpStatus, body));
  TEST_ASSERT_EQUAL_INT(200, httpStatus);
  TEST_ASSERT_EQUAL_STRING("{\"ok\":true}", body.c_str());
}

void test_client_refuses_a_header_block_one_byte_over_the_limit() {
  resetNetwork();
  expectRefused(headerBlockSpec(kMaxHttpHeaderBytes + 1U), "header block one byte over the limit");
}

void test_client_accepts_a_body_of_exactly_the_limit() {
  resetNetwork();
  int httpStatus = 0;
  std::string body;
  ResponseSpec spec;
  spec.body = std::string(kMaxHttpBodyBytes, 'b');
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_EQUAL_INT(200, httpStatus);
  TEST_ASSERT_EQUAL_UINT32(kMaxHttpBodyBytes, body.size());
}

void test_client_refuses_a_body_over_the_limit() {
  resetNetwork();
  ResponseSpec spec;
  spec.body = std::string(kMaxHttpBodyBytes + 1U, 'x');
  expectRefused(spec, "body over the limit");
}

void test_client_refuses_a_response_without_a_blank_line() {
  resetNetwork();
  ResponseSpec spec;
  spec.blankLine = false;
  expectRefused(spec, "no blank line before the body");
}

void test_client_refuses_a_status_line_without_http() {
  resetNetwork();
  // Unreadable status is 0; the MAC covers 0, and a status below 100 is refused.
  ResponseSpec spec;
  spec.statusLine = "200 OK";
  spec.macStatus = 0;
  expectRefused(spec, "status line without HTTP/");
}

void test_client_times_out_on_a_silent_server() {
  resetNetwork();
  int httpStatus = -1;
  std::string body;
  const unsigned long before = millis();
  HostNetwork& net = hostNetwork();
  net.responder = nullptr;
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  String responseBody;
  TEST_ASSERT_FALSE(client.postSync(String("{}"), httpStatus, responseBody));
  TEST_ASSERT_EQUAL_INT(0, httpStatus);
  TEST_ASSERT_TRUE(millis() - before >= 4000UL);
}

// The worker does nothing else meanwhile, and a new pairing waits for it.
void test_client_gives_up_on_a_silent_server() {
  resetNetwork();
  int httpStatus = -1;
  std::string body;
  const unsigned long before = millis();
  ResponseSpec late;
  hostNetwork().answerAfterMs = 6000;
  TEST_ASSERT_FALSE(syncWith(late, httpStatus, body));
  TEST_ASSERT_LESS_THAN_UINT32(5000, millis() - before);
}

void test_client_does_not_wait_for_an_answer_to_a_cut_request() {
  resetNetwork();
  int httpStatus = -1;
  std::string body;
  // The header fits, the body does not.
  hostNetwork().bytesAccepted = 330;
  const unsigned long before = millis();
  SetupStateStore store;
  store.begin();
  InventatoryClient client;
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  String responseBody;
  std::string payload(400, 'x');
  TEST_ASSERT_FALSE(client.postSync(toFirmwareString(payload), httpStatus, responseBody));
  TEST_ASSERT_LESS_THAN_UINT32(100, millis() - before);
  TEST_ASSERT_EQUAL_STRING("request cut short", client.lastFailure());
}

void test_client_keeps_an_unsafe_host_name_out_of_the_request() {
  resetNetwork();
  hostNetwork().mdnsHostName = "pc\r\nX-Inventatory-Counter: 9";
  int httpStatus = -1;
  std::string body;
  TEST_ASSERT_TRUE(syncWith(ResponseSpec{}, httpStatus, body));
  const auto& request = hostNetwork().request;
  TEST_ASSERT_TRUE(request.find("Host: 192.168.1.20:8787\r\n") != std::string::npos);
  TEST_ASSERT_TRUE(request.find("X-Inventatory-Counter: 9") == std::string::npos);
}

void test_client_refuses_when_no_server_is_found() {
  resetNetwork();
  hostNetwork().mdnsFindsServer = false;
  int httpStatus = -1;
  std::string body;
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  String responseBody;
  TEST_ASSERT_FALSE(client.postSync(String("{}"), httpStatus, responseBody));
  TEST_ASSERT_EQUAL_INT(0, httpStatus);
}

void test_client_refuses_when_the_connection_fails() {
  resetNetwork();
  hostNetwork().connectSucceeds = false;
  ResponseSpec spec;
  expectRefused(spec, "TCP connection refused");
}

// The PC may have got a new address since.
void test_client_looks_for_the_pc_again_after_three_failed_connections() {
  resetNetwork();
  int httpStatus = -1;
  std::string body;
  SetupStateStore store;
  store.begin();
  InventatoryClient client;
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  hostNetwork().connectSucceeds = false;
  String responseBody;
  // Three times, because one lost packet doesn't mean that the PC has moved.
  for (int attempt = 0; attempt < 3; ++attempt) {
    TEST_ASSERT_FALSE(client.postSync(String("{}"), httpStatus, responseBody));
    TEST_ASSERT_EQUAL_INT(1, hostNetwork().mdnsQueries);
    delay(ENDPOINT_RESOLVE_RETRY_INTERVAL_MS);
  }
  TEST_ASSERT_FALSE(client.postSync(String("{}"), httpStatus, responseBody));
  TEST_ASSERT_EQUAL_INT(2, hostNetwork().mdnsQueries);
}

void test_client_refuses_when_wifi_is_down() {
  resetNetwork();
  hostNetwork().accessPointUp = false;
  ResponseSpec spec;
  expectRefused(spec, "Wi-Fi not connected");
  TEST_ASSERT_TRUE(hostNetwork().request.empty());
}

void test_client_gives_every_request_a_higher_counter() {
  resetNetwork();
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));

  unsigned long long previous = 0;
  for (int attempt = 0; attempt < 3; ++attempt) {
    hostNetwork().responded = false;
    hostNetwork().readPos = 0;
    hostNetwork().responder = [](const std::string& request) {
      ResponseSpec spec;
      return makeResponse(request, spec);
    };
    int httpStatus = 0;
    String responseBody;
    TEST_ASSERT_TRUE(client.postSync(String("{}"), httpStatus, responseBody));
    const unsigned long long counter = std::strtoull(counterOf(hostNetwork().request).c_str(), nullptr, 10);
    TEST_ASSERT_TRUE(counter > previous);
    previous = counter;
  }
}

void test_client_connects_with_a_millisecond_timeout() {
  // WiFiClient::setTimeout() takes seconds on the ESP32 core; the client passes milliseconds to connect().
  resetNetwork();
  ResponseSpec spec;
  int httpStatus = -1;
  std::string body;
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_EQUAL_INT32(500, hostNetwork().lastConnectTimeoutMs);
}

void test_client_connects_again_after_a_lost_packet() {
  for (const int lost : {1, 2}) {
    resetNetwork();
    hostNetwork().lostConnects = lost;
    ResponseSpec spec;
    int httpStatus = -1;
    std::string body;
    const unsigned long before = millis();
    TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
    TEST_ASSERT_LESS_THAN_UINT32(lost * 500U + 100U, millis() - before);
  }
  // Pairing again counts on this limit.
  resetNetwork();
  hostNetwork().lostConnects = 100;
  ResponseSpec spec;
  const unsigned long before = millis();
  expectRefused(spec, "no connection");
  TEST_ASSERT_LESS_THAN_UINT32(1600, millis() - before);
}

void test_client_waits_for_the_second_packet_of_an_answer() {
  std::size_t length = 2;
  for (std::size_t firstPacket = 1; firstPacket < length; ++firstPacket) {
    resetNetwork();
    hostNetwork().firstPacket = firstPacket;
    ResponseSpec spec;
    int httpStatus = -1;
    std::string body;
    TEST_ASSERT_TRUE_MESSAGE(syncWith(spec, httpStatus, body), std::to_string(firstPacket).c_str());
    length = hostNetwork().response.size();
  }
  TEST_ASSERT_GREATER_THAN(100, length);
}

void test_client_does_not_wait_for_the_pc_to_hang_up() {
  resetNetwork();
  hostNetwork().hangsUp = false;
  ResponseSpec spec;
  int httpStatus = -1;
  std::string body;
  const unsigned long before = millis();
  TEST_ASSERT_TRUE(syncWith(spec, httpStatus, body));
  TEST_ASSERT_LESS_THAN_UINT32(100, millis() - before);
}

void test_client_asks_mdns_again_when_the_pc_is_wrong_or_silent() {
  // A host that signs its reply wrong or not at all is dropped at once, and a silent one after three exchanges.
  resetNetwork();
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  const auto unsigned_reply = [](const std::string&) {
    return std::string("HTTP/1.1 200 OK\r\nContent-Length: 2\r\nConnection: close\r\n\r\n{}");
  };
  const auto exchange = [&]() {
    hostNetwork().responded = false;
    hostNetwork().readPos = 0;
    int httpStatus = 0;
    String responseBody;
    return client.postSync(String("{}"), httpStatus, responseBody);
  };
  hostNetwork().responder = unsigned_reply;
  TEST_ASSERT_FALSE(exchange());
  TEST_ASSERT_EQUAL_INT(1, hostNetwork().mdnsQueries);
  // The resolve retry interval passes; the next exchange queries mDNS again and reaches the real server.
  delay(6000UL);
  hostNetwork().responder = [](const std::string& request) {
    ResponseSpec spec;
    return makeResponse(request, spec);
  };
  TEST_ASSERT_TRUE(exchange());
  TEST_ASSERT_EQUAL_INT(2, hostNetwork().mdnsQueries);
  hostNetwork().responder = nullptr;
  for (int attempt = 0; attempt < 3; ++attempt) {
    delay(6000UL);
    TEST_ASSERT_FALSE(exchange());
    TEST_ASSERT_EQUAL_INT(2, hostNetwork().mdnsQueries);
  }
  delay(6000UL);
  TEST_ASSERT_FALSE(exchange());
  TEST_ASSERT_EQUAL_INT(3, hostNetwork().mdnsQueries);
}

void test_client_firmware_request_carries_a_full_binary_chunk() {
  // A firmware chunk is raw image bytes: every byte value, at the body limit, MAC over all of it.
  resetNetwork();
  ResponseSpec spec;
  spec.body.resize(kMaxHttpBodyBytes);
  for (std::size_t index = 0; index < spec.body.size(); ++index) spec.body[index] = static_cast<char>(index & 0xffU);
  HostNetwork& net = hostNetwork();
  net.responder = [spec](const std::string& request) { return makeResponse(request, spec); };
  InventatoryClient client;
  SetupStateStore store;
  store.begin();
  InventatoryClientConfig config;
  config.deviceId = kDeviceId;
  config.token = kToken;
  config.transportCounterStore = &store;
  TEST_ASSERT_TRUE(client.begin(config));
  const String requestBody = "{\"offset\":0}";
  int httpStatus = 0;
  String responseBody;
  TEST_ASSERT_TRUE(client.postFirmware("/api/v1/device/firmware/chunk", requestBody, httpStatus, responseBody));
  TEST_ASSERT_EQUAL_INT(200, httpStatus);
  TEST_ASSERT_TRUE(toStd(responseBody) == spec.body);

  const std::string& request = net.request;
  TEST_ASSERT_EQUAL_UINT32(0U, request.find("POST /api/v1/device/firmware/chunk HTTP/1.1\r\n"));
  const uint64_t counter = std::strtoull(counterOf(request).c_str(), nullptr, 10);
  const String mac = deviceRequestMac(String(kToken), "POST", "/api/v1/device/firmware/chunk", String(kDeviceId),
                                      counter, requestBody);
  TEST_ASSERT_TRUE(request.find(std::string("X-Inventatory-Mac: ") + mac.c_str() + "\r\n") != std::string::npos);
}

void runHostClientFramingTests() {
  RUN_TEST(test_client_accepts_a_signed_response);
  RUN_TEST(test_client_reports_a_signed_status_other_than_200);
  RUN_TEST(test_client_authenticates_a_body_with_a_nul_byte_by_its_full_length);
  RUN_TEST(test_client_refuses_a_repeated_content_length);
  RUN_TEST(test_client_refuses_a_repeated_mac_header);
  RUN_TEST(test_client_refuses_chunked_transfer_encoding);
  RUN_TEST(test_client_refuses_a_nul_byte_in_the_header_block);
  RUN_TEST(test_client_accepts_a_header_block_of_exactly_the_limit);
  RUN_TEST(test_client_refuses_a_header_block_one_byte_over_the_limit);
  RUN_TEST(test_client_accepts_a_body_of_exactly_the_limit);
  RUN_TEST(test_client_requires_content_length_to_match_the_body);
  RUN_TEST(test_client_refuses_a_wrong_mac);
  RUN_TEST(test_client_binds_the_status_into_the_mac);
  RUN_TEST(test_client_requires_the_request_counter_to_be_echoed);
  RUN_TEST(test_client_requires_protocol_version_one);
  RUN_TEST(test_client_refuses_a_header_block_over_the_limit);
  RUN_TEST(test_client_refuses_a_body_over_the_limit);
  RUN_TEST(test_client_refuses_a_response_without_a_blank_line);
  RUN_TEST(test_client_refuses_a_status_line_without_http);
  RUN_TEST(test_client_times_out_on_a_silent_server);
  RUN_TEST(test_client_refuses_when_no_server_is_found);
  RUN_TEST(test_client_refuses_when_the_connection_fails);
  RUN_TEST(test_client_looks_for_the_pc_again_after_three_failed_connections);
  RUN_TEST(test_client_refuses_when_wifi_is_down);
  RUN_TEST(test_client_gives_every_request_a_higher_counter);
  RUN_TEST(test_client_connects_with_a_millisecond_timeout);
  RUN_TEST(test_client_connects_again_after_a_lost_packet);
  RUN_TEST(test_client_waits_for_the_second_packet_of_an_answer);
  RUN_TEST(test_client_does_not_wait_for_the_pc_to_hang_up);
  RUN_TEST(test_client_asks_mdns_again_when_the_pc_is_wrong_or_silent);
  RUN_TEST(test_client_firmware_request_carries_a_full_binary_chunk);
  RUN_TEST(test_client_gives_up_on_a_silent_server);
  RUN_TEST(test_client_does_not_wait_for_an_answer_to_a_cut_request);
  RUN_TEST(test_client_keeps_an_unsafe_host_name_out_of_the_request);
}
