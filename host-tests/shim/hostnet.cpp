// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "hostnet.h"

#include "ESPmDNS.h"
#include "WiFi.h"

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

bool WiFiClient::connect(IPAddress, uint16_t, int32_t timeoutMs) {
  HostNetwork& net = hostNetwork();
  net.lastConnectTimeoutMs = timeoutMs;
  net.request.clear();
  net.response.clear();
  net.readPos = 0;
  net.responded = false;
  if (net.connectSucceeds && WiFi.isConnected()) return true;
  delay(std::min<unsigned long>(net.connectFailsAfterMs, static_cast<unsigned long>(timeoutMs)));
  return false;
}

bool WiFiClient::connected() {
  const HostNetwork& net = hostNetwork();
  // The server closes after its response, as with "Connection: close".
  return !(net.responded && !net.response.empty() && net.readPos >= net.response.size());
}

int WiFiClient::available() {
  HostNetwork& net = hostNetwork();
  if (!net.responded && net.responder) {
    net.responded = true;
    net.response = net.responder(net.request);
    net.answerAt = host_tasks::uptime() + net.answerAfterMs;
  }
  if (host_tasks::uptime() < net.answerAt) return 0;
  return static_cast<int>(net.response.size() - net.readPos);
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
