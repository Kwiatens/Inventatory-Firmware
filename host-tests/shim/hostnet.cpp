// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "hostnet.h"

#include "ESPmDNS.h"
#include "WiFi.h"
#include "mdns.h"

#include <algorithm>
#include <memory>

namespace {
std::unique_ptr<HostNetwork> network;
}

WiFiClass WiFi;
MDNSClass MDNS;

HostNetwork& hostNetwork() {
  if (!network) resetHostNetwork();
  return *network;
}

void resetHostNetwork() {
  network = std::make_unique<HostNetwork>();
  WiFi.joinNow();
}

esp_err_t mdns_query_ptr(const char* service, const char* protocol, uint32_t, std::size_t maxResults,
                         mdns_result_t** results) {
  constexpr unsigned long kFirstAnswerMs = 50;
  HostNetwork& net = hostNetwork();
  ++net.mdnsQueries;
  net.mdnsService = std::string(service) + "." + protocol;
  std::vector<std::pair<std::vector<IPAddress>, uint16_t>> answers;
  for (const auto& [address, port] : net.otherPcs) answers.push_back({{address}, port});
  if (net.mdnsFindsServer) {
    answers.push_back({net.hasMoreAddresses ? net.moreAddresses : std::vector<IPAddress>(), net.serverPort});
    answers.back().first.push_back(net.serverAddress);
  }
  const bool endsEarly = answers.size() >= maxResults;
  if (endsEarly) answers.resize(maxResults);
  delay(endsEarly ? std::min(kFirstAnswerMs, net.mdnsTakesMs) : net.mdnsTakesMs);
  *results = nullptr;
  // The first answer comes first in the list too.
  for (auto answer = answers.rbegin(); answer != answers.rend(); ++answer) {
    const auto& [addresses, port] = *answer;
    mdns_ip_addr_t* ip = nullptr;
    for (auto address = addresses.rbegin(); address != addresses.rend(); ++address) {
      ip = new mdns_ip_addr_t{{{{static_cast<uint32_t>(*address)}}, ESP_IPADDR_TYPE_V4}, ip};
    }
    // A PC has both kinds of address.
    ip = new mdns_ip_addr_t{{{{0x000080FEU}}, ESP_IPADDR_TYPE_V6}, ip};
    *results = new mdns_result_t{*results, net.mdnsHostName.data(), port, ip};
    ++net.mdnsResults;
  }
  return 0;
}

void mdns_query_results_free(mdns_result_t* results) {
  while (results != nullptr) {
    mdns_result_t* next = results->next;
    while (results->addr != nullptr) {
      mdns_ip_addr_t* nextAddress = results->addr->next;
      delete results->addr;
      results->addr = nextAddress;
    }
    delete results;
    --hostNetwork().mdnsResults;
    results = next;
  }
}

bool WiFiClient::connect(IPAddress address, uint16_t port, int32_t timeoutMs) {
  HostNetwork& net = hostNetwork();
  net.lastConnectTimeoutMs = timeoutMs;
  net.request.clear();
  net.response.clear();
  net.readPos = 0;
  net.responded = false;
  net.toOtherPc = std::any_of(net.otherPcs.begin(), net.otherPcs.end(), [&](const auto& pc) {
    return static_cast<uint32_t>(pc.first) == static_cast<uint32_t>(address) && pc.second == port;
  });
  const bool dead = std::any_of(net.deadAddresses.begin(), net.deadAddresses.end(), [&](const IPAddress& other) {
    return static_cast<uint32_t>(other) == static_cast<uint32_t>(address);
  });
  if (dead || net.lostConnects > 0) {
    if (!dead) --net.lostConnects;
    delay(static_cast<unsigned long>(timeoutMs));
    return false;
  }
  if (net.connectSucceeds && WiFi.isConnected()) return true;
  delay(std::min<unsigned long>(net.connectFailsAfterMs, static_cast<unsigned long>(timeoutMs)));
  return false;
}

bool WiFiClient::connected() {
  const HostNetwork& net = hostNetwork();
  // The server closes after its response, as with "Connection: close".
  return !(net.hangsUp && net.responded && !net.response.empty() && net.readPos >= net.response.size());
}

int WiFiClient::available() {
  HostNetwork& net = hostNetwork();
  if (!net.responded && net.responder) {
    net.responded = true;
    net.response = net.toOtherPc ? "HTTP/1.1 401 Unauthorized\r\nContent-Length: 0\r\n\r\n" : net.responder(net.request);
    net.answerAt = host_tasks::uptime() + net.answerAfterMs;
  }
  if (host_tasks::uptime() < net.answerAt) return 0;
  const std::size_t arrived =
      host_tasks::uptime() < net.answerAt + 50 ? std::min(net.firstPacket, net.response.size()) : net.response.size();
  return static_cast<int>(arrived - std::min(net.readPos, arrived));
}

int WiFiClient::read() {
  HostNetwork& net = hostNetwork();
  if (net.readPos >= net.response.size()) return -1;
  return static_cast<unsigned char>(net.response[net.readPos++]);
}

size_t WiFiClient::write(const uint8_t* data, size_t length) {
  HostNetwork& net = hostNetwork();
  const std::size_t limit = net.bytesAccepted;
  const auto taken = std::min(length, limit - std::min(limit, net.request.size()));
  net.request.append(reinterpret_cast<const char*>(data), taken);
  return taken;
}

size_t WiFiClient::printf(const char* format, ...) {
  char text[1024];
  va_list args;
  va_start(args, format);
  std::vsnprintf(text, sizeof(text), format, args);
  va_end(args);
  return print(text);
}
