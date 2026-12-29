// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host stand-in for the Arduino core. Implements only what the firmware calls, with Arduino results, so
// host tests run the same logic as the device. The pins, the scanner module and the clock behind it are in
// host_board.h and host_tasks.h.
#pragma once

#include "host_board.h"
#include "host_tasks.h"

#include <esp_system.h>

#include <algorithm>
#include <cctype>
#include <cstdarg>
#include <cstddef>
#include <cstdio>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <type_traits>

// Templates instead of Arduino's min()/max() macros, to avoid macro side effects.
template <typename A, typename B>
constexpr auto min(A a, B b) {
  return a < b ? a : b;
}

template <typename A, typename B>
constexpr auto max(A a, B b) {
  return a > b ? a : b;
}

class String {
 public:
  String() = default;
  String(const char* text) : data_(text != nullptr ? text : "") {}
  String(char value) : data_(1, value) {}
  String(int value) : data_(std::to_string(value)) {}
  String(unsigned int value) : data_(std::to_string(value)) {}
  String(long value) : data_(std::to_string(value)) {}
  String(unsigned long value) : data_(std::to_string(value)) {}
  String(unsigned long value, int base) {
    char text[24];
    std::snprintf(text, sizeof(text), base == 16 ? "%lx" : "%lu", value);
    data_ = text;
  }
  String(long long value) : data_(std::to_string(value)) {}
  String(unsigned long long value) : data_(std::to_string(value)) {}

  String& operator+=(const String& other) {
    data_ += other.data_;
    return *this;
  }
  String& operator+=(const char* text) {
    data_ += text != nullptr ? text : "";
    return *this;
  }
  String& operator+=(char value) {
    data_ += value;
    return *this;
  }

  friend String operator+(const String& left, const String& right) {
    String result(left);
    result += right;
    return result;
  }
  friend String operator+(const String& left, const char* right) {
    String result(left);
    result += right;
    return result;
  }
  friend String operator+(const char* left, const String& right) {
    String result(left);
    result += right;
    return result;
  }
  friend String operator+(const String& left, char right) {
    String result(left);
    result += right;
    return result;
  }
  friend String operator+(char left, const String& right) {
    String result(left);
    result += right;
    return result;
  }
  // A number is added as text, as in the real library. Without this it would turn into a char.
  template <typename Number, typename = std::enable_if_t<std::is_integral_v<Number> && !std::is_same_v<Number, char>>>
  friend String operator+(const String& left, Number right) {
    return left + String(right);
  }

  friend bool operator==(const String& left, const String& right) { return left.data_ == right.data_; }
  friend bool operator!=(const String& left, const String& right) { return !(left == right); }
  friend bool operator<(const String& left, const String& right) { return left.data_ < right.data_; }
  friend bool operator>(const String& left, const String& right) { return right < left; }
  friend bool operator<=(const String& left, const String& right) { return !(right < left); }
  friend bool operator>=(const String& left, const String& right) { return !(left < right); }

  unsigned int length() const { return static_cast<unsigned int>(data_.size()); }
  const char* c_str() const { return data_.c_str(); }

  // Arduino does not bounds-check operator[]; the host build does.
  char& operator[](unsigned int index) { return data_.at(index); }
  char operator[](unsigned int index) const { return data_.at(index); }
  void setCharAt(unsigned int index, char value) {
    if (index < length()) data_[index] = value;
  }

  void reserve(unsigned int size) { data_.reserve(size); }

  // remove(index) truncates; remove(index, count) deletes count characters.
  void remove(unsigned int index) {
    if (index < length()) data_.resize(index);
  }
  void remove(unsigned int index, unsigned int count) {
    if (index >= length()) return;
    data_.erase(index, count);
  }

  void clear() { data_.clear(); }

  void trim() {
    std::size_t begin = 0;
    while (begin < data_.size() && std::isspace(static_cast<unsigned char>(data_[begin])) != 0) ++begin;
    std::size_t end = data_.size();
    while (end > begin && std::isspace(static_cast<unsigned char>(data_[end - 1])) != 0) --end;
    data_ = data_.substr(begin, end - begin);
  }

  bool equalsIgnoreCase(const String& other) const {
    if (length() != other.length()) return false;
    for (std::size_t index = 0; index < data_.size(); ++index) {
      if (std::tolower(static_cast<unsigned char>(data_[index])) !=
          std::tolower(static_cast<unsigned char>(other.data_[index]))) {
        return false;
      }
    }
    return true;
  }

  int indexOf(char value, unsigned int fromIndex = 0) const {
    if (fromIndex >= length()) return -1;
    const auto found = data_.find(value, fromIndex);
    return found == std::string::npos ? -1 : static_cast<int>(found);
  }

  int indexOf(const String& needle, unsigned int fromIndex = 0) const {
    if (fromIndex >= length()) return -1;
    const auto found = data_.find(needle.data_, fromIndex);
    return found == std::string::npos ? -1 : static_cast<int>(found);
  }

  bool startsWith(const String& prefix) const {
    return prefix.length() <= length() && data_.compare(0, prefix.length(), prefix.data_) == 0;
  }

  // Like Arduino: end clamps to length; empty result when begin is at or past end.
  String substring(unsigned int beginIndex) const { return substring(beginIndex, length()); }
  String substring(unsigned int beginIndex, unsigned int endIndex) const {
    endIndex = std::min(endIndex, length());
    if (beginIndex >= endIndex) return String();
    String result;
    result.data_ = data_.substr(beginIndex, endIndex - beginIndex);
    return result;
  }

  long toInt() const { return std::atol(data_.c_str()); }

  // Copies at most bufferSize - 1 characters and always terminates the buffer.
  unsigned int getBytes(unsigned char* buffer, unsigned int bufferSize) const {
    if (buffer == nullptr || bufferSize == 0) return 0;
    const auto count = std::min<std::size_t>(data_.size(), bufferSize - 1U);
    std::memcpy(buffer, data_.data(), count);
    buffer[count] = '\0';
    return static_cast<unsigned int>(count);
  }

 private:
  std::string data_;
};

// The clock moves only in delay() and vTaskDelay(), so timeouts are deterministic.
inline unsigned long millis() { return host_tasks::now(); }
inline void delay(unsigned long ms) { host_tasks::sleep(ms); }
inline void delayMicroseconds(unsigned int) {}

class IPAddress {
 public:
  IPAddress() = default;
  IPAddress(uint8_t a, uint8_t b, uint8_t c, uint8_t d) : bytes_{a, b, c, d} {}
  explicit IPAddress(uint32_t address) { std::memcpy(bytes_, &address, sizeof(bytes_)); }
  explicit operator uint32_t() const {
    uint32_t address = 0;
    std::memcpy(&address, bytes_, sizeof(bytes_));
    return address;
  }
  String toString() const {
    return String(static_cast<int>(bytes_[0])) + "." + String(static_cast<int>(bytes_[1])) + "." +
           String(static_cast<int>(bytes_[2])) + "." + String(static_cast<int>(bytes_[3]));
  }

 private:
  uint8_t bytes_[4]{};
};

class Print {
 public:
  virtual ~Print() = default;
  virtual size_t write(uint8_t byte) = 0;
  virtual size_t write(const uint8_t* buffer, size_t size) = 0;

  size_t print(const char* text) { return write(reinterpret_cast<const uint8_t*>(text), std::strlen(text)); }
  size_t print(const String& text) { return print(text.c_str()); }
  size_t print(const IPAddress& address) { return print(address.toString()); }
  size_t print(char value) { return write(static_cast<uint8_t>(value)); }
  template <typename Number>
  size_t print(Number value) {
    return print(String(value));
  }
  size_t println() { return print("\r\n"); }
  template <typename Value>
  size_t println(const Value& value) {
    return print(value) + println();
  }
  size_t printf(const char* format, ...) __attribute__((format(printf, 2, 3))) {
    char text[256];
    va_list args;
    va_start(args, format);
    std::vsnprintf(text, sizeof(text), format, args);
    va_end(args);
    return print(text);
  }
};

// Keeps what the firmware prints, so a test can check that no secret reaches the log.
class HostSerial : public Print {
 public:
  void begin(unsigned long) {}
  size_t write(uint8_t byte) override { return write(&byte, 1); }
  size_t write(const uint8_t* buffer, size_t size) override {
    hostBoard().log(reinterpret_cast<const char*>(buffer), size);
    return size;
  }
  using Print::print;
  explicit operator bool() const { return true; }
};
inline HostSerial Serial;

using byte = uint8_t;

#define HEX 16
#define HIGH 1
#define LOW 0
#define INPUT 0
#define OUTPUT 1
#define INPUT_PULLUP 2
#define SERIAL_8N1 0
#define ADC_11db 3
#define constrain(value, low, high) ((value) < (low) ? (low) : ((value) > (high) ? (high) : (value)))

inline void pinMode(int, int) {}
inline void digitalWrite(int pin, int level) { hostBoard().setPin(pin, level); }
inline int digitalRead(int pin) { return hostBoard().rowIsLow(pin) ? LOW : HIGH; }
inline void analogSetPinAttenuation(int, int) {}
inline uint32_t analogReadMilliVolts(int pin) {
  if (hostBoard().adcInReset) {
    std::fputs("The chip hangs here: its ADC is still in reset.\n", stderr);
    std::abort();
  }
  return hostBoard().pinMillivolts[pin];
}

inline bool setCpuFrequencyMhz(uint32_t mhz) {
  hostBoard().cpuMhz = mhz;
  return true;
}

struct EspClass {
  [[noreturn]] void restart() { host_tasks::stopChip(host_tasks::ChipStop::Restart); }
  uint32_t getCycleCount() { return cycles += 10; }
  uint32_t cycles = 0;
};
inline EspClass ESP;

// The UART of the GM65. A closed port loses what the module sends.
class HardwareSerial {
 public:
  explicit HardwareSerial(int) {}
  void setRxBufferSize(size_t bytes) { hostBoard().uartRxBytes = bytes; }
  void begin(unsigned long, int, int, int txPin) {
    txPin_ = txPin;
    hostBoard().setPin(txPin_, HIGH);
    hostBoard().scanner.openPort();
  }
  void end() {
    // Nobody drives the pin now, and a line like that wakes the module.
    hostBoard().setPin(txPin_, LOW);
    hostBoard().scanner.closePort();
  }
  void setTimeout(unsigned long) {}
  int available() { return hostBoard().scanner.available(); }
  int read() { return hostBoard().scanner.readByte(); }
  size_t write(const uint8_t* bytes, size_t length) {
    if (!hostBoard().held[txPin_]) hostBoard().scanner.receive(bytes, length);
    return length;
  }
  void flush() {}

 private:
  int txPin_ = 0;
};
