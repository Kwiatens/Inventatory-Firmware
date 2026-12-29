// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Network state shared by the host WiFi, mDNS and TCP stand-ins. Tests set conditions here.
#pragma once

#include "Arduino.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <string>
#include <utility>
#include <vector>

struct HostNetwork {
  // The access point. The scanner joins it with WiFi.begin(), after joinMs.
  std::atomic<bool> accessPointUp{true};
  std::string ssid = "bench";
  std::string password = "password";
  unsigned long joinMs = 300;
  int32_t channel = 6;

  std::atomic<bool> mdnsFindsServer{true};
  std::string mdnsHostName = "inventatory.local";
  // How long the chip looks for PCs. A search for only one ends with the first answer.
  unsigned long mdnsTakesMs = 0;
  // PCs that belong to somebody else, as address and port. They answer first, and refuse every request.
  std::vector<std::pair<IPAddress, uint16_t>> otherPcs;
  // What the last search asked for.
  std::string mdnsService;
  // Search results that nobody has freed.
  int mdnsResults = 0;
  IPAddress serverAddress{192, 168, 1, 20};
  // The PC announces these before its real address, like one with a VPN or Docker.
  std::vector<IPAddress> moreAddresses;
  std::atomic<bool> hasMoreAddresses{true};
  // Nothing answers there.
  std::vector<IPAddress> deadAddresses;
  uint16_t serverPort = 8787;
  std::atomic<bool> connectSucceeds{true};
  // How long a connection attempt takes before it fails; the caller's own limit applies.
  unsigned long connectFailsAfterMs = 0;
  // This many attempts get no answer, because a packet got lost.
  std::atomic<int> lostConnects{0};
  // The PC hangs up after its answer. That packet can get lost too.
  bool hangsUp = true;
  // Bytes the connection takes before it breaks, as when Wi-Fi drops in the middle of a request.
  std::atomic<std::size_t> bytesAccepted{SIZE_MAX};

  // Gets the whole request at the first read and returns the bytes to answer. Unset or an empty answer: silence.
  std::function<std::string(const std::string& request)> responder;
  // When the answer arrives, counted from the request.
  unsigned long answerAfterMs = 0;
  // The answer comes in two packets. This many bytes are in the first one, and the other one comes 50 ms later.
  std::size_t firstPacket = SIZE_MAX;

  // The last connection, for tests of the client itself.
  std::string request;
  std::string response;
  std::size_t readPos = 0;
  bool responded = false;
  bool toOtherPc = false;
  unsigned long long answerAt = 0;
  long lastConnectTimeoutMs = -1;
  std::atomic<int> mdnsQueries{0};
};

HostNetwork& hostNetwork();
// Back to a working network with no responder, and the scanner joined to it.
void resetHostNetwork();
