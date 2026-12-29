// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host WiFi stand-in: only the calls the firmware makes.
#pragma once

#include "Arduino.h"
#include "WiFiClient.h"
#include "hostnet.h"

#include <atomic>

enum wl_status_t { WL_IDLE_STATUS = 0, WL_CONNECTED = 3, WL_DISCONNECTED = 6 };
enum wifi_mode_t { WIFI_OFF = 0, WIFI_STA = 1 };

class WiFiClass {
 public:
  void mode(wifi_mode_t mode) {
    mode_ = mode;
    if (mode != WIFI_OFF) return;
    joinedAt_ = kNotJoined;
    // Whether the chip remembers it is not documented.
    wideChannel_ = true;
  }
  wifi_mode_t getMode() const { return mode_; }
  void setAutoConnect(bool) {}
  void setAutoReconnect(bool) {}
  void persistent(bool) {}
  void setSleep(bool sleep) { sleeping_ = sleep; }
  void begin(const char* ssid, const char* password, int32_t channel = 0) {
    ++joinAttempts_;
    searchedFrom_ = channel;
    mode_ = WIFI_STA;
    wideChannelAtJoin_ = wideChannel_.load();
    const HostNetwork& net = hostNetwork();
    const bool accepted = net.accessPointUp && net.ssid == ssid && net.password == password;
    joinedAt_ = accepted ? host_tasks::uptime() + net.joinMs : kNotJoined;
  }
  void disconnect(bool radioOff = false) {
    joinedAt_ = kNotJoined;
    if (radioOff) mode(WIFI_OFF);
  }
  wl_status_t status() const {
    const HostNetwork& net = hostNetwork();
    if (!net.accessPointUp) joinedAt_ = kNotJoined;
    return joinedAt_ <= host_tasks::uptime() ? WL_CONNECTED : WL_DISCONNECTED;
  }
  bool isConnected() const { return status() == WL_CONNECTED; }
  int RSSI() const { return -50; }
  int32_t channel() const { return hostNetwork().channel; }
  IPAddress localIP() const { return {192, 168, 1, 30}; }
  IPAddress subnetMask() const { return {255, 255, 255, 0}; }
  bool hostByName(const char*, IPAddress&) { return false; }

  // For tests.
  void joinNow() { joinedAt_ = 0; }
  int joinAttempts() const { return joinAttempts_; }
  int32_t searchedFrom() const { return searchedFrom_; }
  bool sleeping() const { return sleeping_; }
  void setWideChannel(bool wide) { wideChannel_ = wide; }
  bool wideChannelAtJoin() const { return wideChannelAtJoin_; }

 private:
  static constexpr unsigned long long kNotJoined = ~0ULL;

  // Both cores ask.
  std::atomic<wifi_mode_t> mode_{WIFI_OFF};
  mutable std::atomic<unsigned long long> joinedAt_{kNotJoined};
  std::atomic<int> joinAttempts_{0};
  std::atomic<int32_t> searchedFrom_{0};
  std::atomic<bool> wideChannel_{true};
  std::atomic<bool> wideChannelAtJoin_{true};
  // As on the chip: it sleeps between packets until somebody says otherwise.
  std::atomic<bool> sleeping_{true};
};

extern WiFiClass WiFi;
