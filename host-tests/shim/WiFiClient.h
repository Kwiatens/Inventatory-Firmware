// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host TCP client stand-in. Writes are recorded; the first read passes the request to the
// test's responder, whose bytes the "server" sends. Framing tests can use any byte sequence.
#pragma once

#include "Arduino.h"
#include "hostnet.h"

class WiFiClient {
 public:
  // No setTimeout(): on the ESP32 core it takes seconds, not milliseconds, so the client passes its
  // connect timeout in milliseconds to connect() instead. A call to setTimeout() fails the host build.
  void setNoDelay(bool) {}

  bool connect(IPAddress address, uint16_t port, int32_t timeoutMs);
  bool connected();
  int available();
  int read();
  void stop() {}
  size_t write(const uint8_t* data, size_t length);
  size_t print(const char* text) { return write(reinterpret_cast<const uint8_t*>(text), std::strlen(text)); }
  size_t printf(const char* format, ...) __attribute__((format(printf, 2, 3)));
};
