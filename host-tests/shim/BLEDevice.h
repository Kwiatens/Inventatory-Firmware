// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host Bluetooth stand-in: the calls the pairing makes, and in HostBluetooth the PC on the other side.
#pragma once

#include "Arduino.h"
#include "esp_gap_ble_api.h"

#include <cstdint>
#include <string>

class BLEServer;
class BLECharacteristic;

struct esp_ble_gatts_cb_param_t {
  struct {
    int reason;
  } disconnect;
};

class BLEServerCallbacks {
 public:
  virtual ~BLEServerCallbacks() = default;
  virtual void onConnect(BLEServer*, esp_ble_gatts_cb_param_t*) {}
  virtual void onDisconnect(BLEServer*) {}
  virtual void onDisconnect(BLEServer*, esp_ble_gatts_cb_param_t*) {}
};

class BLESecurityCallbacks {
 public:
  virtual ~BLESecurityCallbacks() = default;
  virtual uint32_t onPassKeyRequest() = 0;
  virtual void onPassKeyNotify(uint32_t) = 0;
  virtual bool onSecurityRequest() = 0;
  virtual void onAuthenticationComplete(esp_ble_auth_cmpl_t) = 0;
  virtual bool onConfirmPIN(uint32_t) = 0;
};

class BLECharacteristicCallbacks {
 public:
  virtual ~BLECharacteristicCallbacks() = default;
  virtual void onWrite(BLECharacteristic*) {}
};

class BLE2902 {};

class BLECharacteristic {
 public:
  static constexpr uint32_t PROPERTY_READ = 1;
  static constexpr uint32_t PROPERTY_WRITE = 2;
  static constexpr uint32_t PROPERTY_NOTIFY = 4;

  void setAccessPermissions(esp_gatt_perm_t) {}
  // The real one owns the descriptor too.
  void addDescriptor(BLE2902* descriptor) { delete descriptor; }
  void setCallbacks(BLECharacteristicCallbacks* callbacks) { callbacks_ = callbacks; }
  void setValue(std::string value) { value_ = std::move(value); }
  std::string getValue() { return value_; }
  void notify() {}

  void writtenByPc(const std::string& value) {
    value_ = value;
    callbacks_->onWrite(this);
  }

 private:
  std::string value_;
  BLECharacteristicCallbacks* callbacks_ = nullptr;
};

class BLEService {
 public:
  // The status characteristic is created first, then the one the PC writes its request to.
  BLECharacteristic* createCharacteristic(const char*, uint32_t properties) {
    return properties & BLECharacteristic::PROPERTY_WRITE ? &request : &status;
  }
  void start() {}

  BLECharacteristic status;
  BLECharacteristic request;
};

class BLEAdvertisementData {
 public:
  void setName(const std::string&) {}
};

class BLEAdvertising {
 public:
  void addServiceUUID(const char*) {}
  void setScanResponseData(BLEAdvertisementData&) {}
  void setScanResponse(bool) {}
};

class BLEServer {
 public:
  void setCallbacks(BLEServerCallbacks* callbacks) { callbacks_ = callbacks; }
  BLEService* createService(const char*) { return &service; }
  BLEAdvertising* getAdvertising() { return &advertising_; }
  void startAdvertising() { advertising = true; }
  uint32_t getConnectedCount() const { return connected ? 1U : 0U; }
  uint16_t getConnId() const { return 0; }
  void disconnect(uint16_t);

  BLEServerCallbacks& callbacks() { return *callbacks_; }

  BLEService service;
  bool advertising = false;
  bool connected = false;

 private:
  BLEAdvertising advertising_;
  BLEServerCallbacks* callbacks_ = nullptr;
};

class BLESecurity {
 public:
  void setStaticPIN(uint32_t pin);
  void setCapability(int) {}
  void setAuthenticationMode(int) {}
  void setInitEncryptionKey(int) {}
  void setRespEncryptionKey(int) {}
  void setKeySize(int) {}
};

// The Bluetooth stack of one boot, and what a PC can do with it.
struct HostBluetooth {
  enum class Fails { Nothing, Controller, Stack };
  Fails fails = Fails::Nothing;
  bool controllerReady = false;
  bool started = false;
  uint32_t passkey = 0;
  BLEServer server;
  BLESecurityCallbacks* security = nullptr;

  bool connect();
  // Types the code a user reads from the screen. The scanner's stack compares it.
  bool pair(uint32_t typedCode);
  void sendRequest(const std::string& request) { server.service.request.writtenByPc(request); }
  std::string status() { return server.service.status.getValue(); }
};

HostBluetooth& hostBluetooth();
void resetHostBluetooth();

class BLEDevice {
 public:
  // Like the library: waits for ever for a controller that cannot start, and does not say when the stack did not.
  static void init(const std::string&) {
    auto& bluetooth = hostBluetooth();
    while (!bluetooth.controllerReady && bluetooth.fails == HostBluetooth::Fails::Controller) delay(1000);
    bluetooth.controllerReady = true;
    bluetooth.started = bluetooth.fails == HostBluetooth::Fails::Nothing;
  }
  // Everything the stack held is gone, and it cannot start again in this boot.
  static void deinit(bool) { resetHostBluetooth(); }
  static void setMTU(uint16_t) {}
  static void setEncryptionLevel(int) {}
  static void setSecurityCallbacks(BLESecurityCallbacks* callbacks) { hostBluetooth().security = callbacks; }
  // Waits for ever when the stack does not run.
  static BLEServer* createServer() {
    while (!hostBluetooth().started) delay(1000);
    return &hostBluetooth().server;
  }
  static void stopAdvertising() { hostBluetooth().server.advertising = false; }
};
