// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Preferences of the Arduino core, on the real NVS library. Only what the stores use.
#pragma once

#include "Arduino.h"
#include "nvs_storage.hpp"

#include <cstddef>
#include <cstdint>
#include <string>

class Preferences {
 public:
  bool begin(const char* name, bool readOnly = false, const char* partition = nullptr);
  void end();
  bool clear();
  bool remove(const char* key);
  bool isKey(const char* key);
  std::size_t freeEntries();
  std::size_t getBytesLength(const char* key);
  std::size_t getBytes(const char* key, void* buffer, std::size_t capacity);
  std::size_t putBytes(const char* key, const void* value, std::size_t length);
  String getString(const char* key, const String& otherwise = String());
  std::size_t putString(const char* key, const String& value);

  bool getBool(const char* key, bool otherwise) { return number<uint8_t>(key, otherwise ? 1 : 0) == 1; }
  uint8_t getUChar(const char* key, uint8_t otherwise) { return number(key, otherwise); }
  uint16_t getUShort(const char* key, uint16_t otherwise) { return number(key, otherwise); }
  int32_t getInt(const char* key, int32_t otherwise) { return number(key, otherwise); }
  uint32_t getUInt(const char* key, uint32_t otherwise) { return number(key, otherwise); }
  uint64_t getULong64(const char* key, uint64_t otherwise) { return number(key, otherwise); }
  std::size_t putBool(const char* key, bool value) { return putNumber<uint8_t>(key, value ? 1 : 0); }
  std::size_t putUChar(const char* key, uint8_t value) { return putNumber(key, value); }
  std::size_t putUShort(const char* key, uint16_t value) { return putNumber(key, value); }
  std::size_t putInt(const char* key, int32_t value) { return putNumber(key, value); }
  std::size_t putUInt(const char* key, uint32_t value) { return putNumber(key, value); }
  std::size_t putULong64(const char* key, uint64_t value) { return putNumber(key, value); }

 private:
  template <typename Number>
  Number number(const char* key, Number otherwise) {
    Number value{};
    return readNumber(nvs::itemTypeOf(value), key, &value, sizeof(value)) == ESP_OK ? value : otherwise;
  }
  template <typename Number>
  std::size_t putNumber(const char* key, Number value) {
    return writeNumber(nvs::itemTypeOf(value), key, &value, sizeof(value)) == ESP_OK ? sizeof(value) : 0;
  }
  esp_err_t readNumber(nvs::ItemType type, const char* key, void* value, std::size_t bytes);
  esp_err_t writeNumber(nvs::ItemType type, const char* key, const void* value, std::size_t bytes);

  bool canWrite() const { return storage_ != nullptr && !readOnly_; }
  std::size_t sizeOf(nvs::ItemType type, const char* key);

  nvs::Storage* storage_ = nullptr;
  std::string partition_;
  uint8_t namespace_ = 0;
  bool readOnly_ = false;
};
