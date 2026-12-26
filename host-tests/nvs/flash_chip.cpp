// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "flash_chip.h"

#include "Preferences.h"
#include "esp_rom_crc.h"
#include "nvs_flash.h"
#include "nvs_storage.hpp"

#include <array>
#include <cstring>
#include <map>
#include <memory>
#include <new>
#include <optional>
#include <string>
#include <vector>

// A power cut is thrown through the library, which cannot free its list of pages then.
extern "C" const char* __lsan_default_suppressions() { return "leak:nvs::Storage::writeMultiPageBlob\n"; }

namespace {

using flash_chip::Fault;
using nvs::ItemType;

constexpr char kDefault[] = "nvs";
constexpr int kDefaultPages = 5;  // partitions.csv

std::map<std::string, std::vector<uint8_t>> cells;

// Thrown out of the access at which the power goes.
struct PowerCut {};

bool armed = false;
Fault fault = Fault::OneRead;
long long goodLeft = 0;
bool failedOnce = false;
std::optional<flash_chip::Failure::Second> second;

enum class Access { Works, Fails, StopsHalfway };

Access access(bool isWrite) {
  const bool counts = fault == Fault::Dead || isWrite != (fault == Fault::OneRead);
  if (!armed || !counts) return Access::Works;
  if (goodLeft > 0) {
    --goodLeft;
    return Access::Works;
  }
  const bool again = failedOnce;
  failedOnce = true;
  if (second) {
    fault = second->fault;
    goodLeft = second->good;
    failedOnce = false;
    second.reset();
    return Access::Fails;
  }
  switch (fault) {
    case Fault::OneRead:
    case Fault::OneWrite: return again ? Access::Works : Access::Fails;
    case Fault::Dead:
    case Fault::WritesDead: return Access::Fails;
    case Fault::PowerCut: throw PowerCut{};
    case Fault::PowerCutInWrite: return Access::StopsHalfway;
  }
  return Access::Works;
}

class ChipPartition : public nvs::Partition {
 public:
  explicit ChipPartition(const std::string& name) : name_(name), cells_(cells.at(name)) {}

  const char* get_partition_name() override { return name_.c_str(); }
  uint32_t get_address() override { return 0; }
  uint32_t get_size() override { return static_cast<uint32_t>(cells_.size()); }

  esp_err_t read_raw(std::size_t from, void* to, std::size_t size) override {
    if (access(false) == Access::Fails) return ESP_ERR_FLASH_OP_FAIL;
    std::memcpy(to, &cells_.at(from), size);
    return ESP_OK;
  }
  esp_err_t write_raw(std::size_t to, const void* from, std::size_t size) override {
    const auto* bytes = static_cast<const uint8_t*>(from);
    return change(size, [&](std::size_t index) { cells_.at(to + index) &= bytes[index]; });
  }
  esp_err_t erase_range(std::size_t to, std::size_t size) override {
    return change(size, [&](std::size_t index) { cells_.at(to + index) = 0xFF; });
  }
  esp_err_t read(std::size_t from, void* to, std::size_t size) override { return read_raw(from, to, size); }
  esp_err_t write(std::size_t to, const void* from, std::size_t size) override { return write_raw(to, from, size); }

 private:
  template <typename ChangeByte>
  esp_err_t change(std::size_t size, ChangeByte changeByte) {
    const auto result = access(true);
    if (result == Access::Fails) return ESP_ERR_FLASH_OP_FAIL;
    const auto done = result == Access::StopsHalfway ? size / 2 : size;
    for (std::size_t index = 0; index < done; ++index) changeByte(index);
    if (result == Access::StopsHalfway) throw PowerCut{};
    return ESP_OK;
  }

  std::string name_;
  std::vector<uint8_t>& cells_;
};

// What nvs_partition_manager.cpp keeps for each partition.
struct OpenPartition {
  std::unique_ptr<ChipPartition> chip;
  std::unique_ptr<nvs::Storage> storage;
};
std::map<std::string, OpenPartition> openPartitions;

nvs::Storage* storageOf(const std::string& partition) {
  const auto found = openPartitions.find(partition);
  return found == openPartitions.end() ? nullptr : found->second.storage.get();
}

const char* nameOf(Fault which) {
  switch (which) {
    case Fault::OneRead: return "one failed read";
    case Fault::OneWrite: return "one failed write";
    case Fault::Dead: return "dead flash";
    case Fault::WritesDead: return "no more writes";
    case Fault::PowerCut: return "power cut";
    case Fault::PowerCutInWrite: return "power cut in a write";
  }
  return "";
}

}  // namespace

namespace flash_chip {

void replace(int queuePages) {
  openPartitions.clear();
  workAgain();
  cells[kDefault].assign(kDefaultPages * SPI_FLASH_SEC_SIZE, 0xFF);
  cells["outbox"].assign(queuePages * SPI_FLASH_SEC_SIZE, 0xFF);
  restart();
}

void restart() {
  openPartitions.clear();
  // The Arduino core opens this one before setup(), and erases it when it has no free page (esp32-hal-misc.c).
  if (nvs_flash_init_partition(kDefault) == ESP_ERR_NVS_NO_FREE_PAGES) {
    ChipPartition(kDefault).erase_range(0, cells.at(kDefault).size());
    nvs_flash_init_partition(kDefault);
  }
}

void workAgain() { armed = false; }

void Failure::during(const std::function<void()>& job) const {
  armed = true;
  fault = fault_;
  goodLeft = good_;
  failedOnce = false;
  second = second_;
  try {
    job();
  } catch (const PowerCut&) {
  } catch (const ChipRestart&) {
  }
}

std::string firstBrokenPromise(const std::vector<Fault>& faults, const std::function<std::string(const Failure&)>& round) {
  for (const auto which : faults) {
    failedOnce = true;
    for (long long good = 0; failedOnce; ++good) {
      const auto broken = round(Failure(which, good));
      if (!broken.empty()) return std::string(nameOf(which)) + " after " + std::to_string(good) + ": " + broken;
    }
  }
  return "";
}

std::string firstBrokenPromiseAfterTwo(const std::function<std::string(const Failure&)>& round) {
  // The second one has to hit what the code does about the first. With 40 instead of 10 nothing more was found.
  constexpr long long kMostBetween = 10;
  for (const auto first : {Fault::OneRead, Fault::OneWrite}) {
    bool firstCame = true;
    for (long long good = 0; firstCame; ++good) {
      for (long long between = 0; firstCame && between < kMostBetween; ++between) {
        const auto broken = round(Failure(first, good).followedBy({Fault::OneWrite, between}));
        firstCame = !second.has_value();
        if (broken.empty()) continue;
        return std::string(nameOf(first)) + " after " + std::to_string(good) + ", and one failed write after " +
               std::to_string(between) + " more: " + broken;
      }
    }
  }
  return "";
}

}  // namespace flash_chip

esp_err_t nvs_flash_init_partition(const char* partition) {
  if (storageOf(partition) != nullptr) return ESP_OK;
  OpenPartition opened;
  opened.chip = std::make_unique<ChipPartition>(partition);
  opened.storage.reset(new (std::nothrow) nvs::Storage(opened.chip.get()));
  const auto result = opened.storage->init(0, opened.chip->get_size() / SPI_FLASH_SEC_SIZE);
  if (result == ESP_OK) openPartitions[partition] = std::move(opened);
  return result;
}

esp_err_t nvs_flash_deinit_partition(const char* partition) {
  return openPartitions.erase(partition) == 1 ? ESP_OK : ESP_ERR_NVS_NOT_INITIALIZED;
}

esp_err_t nvs_get_stats(const char* partition, nvs_stats_t* stats) {
  auto* storage = storageOf(partition == nullptr ? kDefault : partition);
  if (storage == nullptr) return ESP_ERR_NVS_NOT_INITIALIZED;
  *stats = {};
  return storage->isValid() ? storage->fillStats(*stats) : ESP_ERR_INVALID_STATE;
}

uint32_t esp_rom_crc32_le(uint32_t crc, const uint8_t* bytes, uint32_t length) {
  // With a table, because the tests spend most of their time in here.
  static const auto table = [] {
    std::array<uint32_t, 256> values{};
    for (uint32_t byte = 0; byte < values.size(); ++byte) {
      auto& value = values[byte] = byte;
      for (int bit = 0; bit < 8; ++bit) value = (value >> 1) ^ (0xEDB88320U & (0U - (value & 1U)));
    }
    return values;
  }();
  crc = ~crc;
  while (length-- > 0) crc = (crc >> 8) ^ table[(crc ^ *bytes++) & 0xFFU];
  return ~crc;
}

// Preferences of the Arduino core 2.0.17.

bool Preferences::begin(const char* name, bool readOnly, const char* partition) {
  if (storage_ != nullptr) return false;
  if (partition != nullptr && nvs_flash_init_partition(partition) != ESP_OK) return false;
  auto* storage = storageOf(partition == nullptr ? kDefault : partition);
  if (storage == nullptr || storage->createOrOpenNamespace(name, !readOnly, namespace_) != ESP_OK) return false;
  storage_ = storage;
  partition_ = partition == nullptr ? kDefault : partition;
  readOnly_ = readOnly;
  return true;
}

void Preferences::end() { storage_ = nullptr; }
bool Preferences::clear() { return canWrite() && storage_->eraseNamespace(namespace_) == ESP_OK; }
bool Preferences::remove(const char* key) { return canWrite() && storage_->eraseItem(namespace_, key) == ESP_OK; }

// Preferences::getType() tries the types one after the other, so a missing key costs many lookups.
bool Preferences::isKey(const char* key) {
  if (storage_ == nullptr) return false;
  uint8_t number[8];
  const struct {
    ItemType type;
    std::size_t bytes;
  } numbers[] = {{ItemType::I8, 1},  {ItemType::U8, 1},  {ItemType::I16, 2}, {ItemType::U16, 2},
                 {ItemType::I32, 4}, {ItemType::U32, 4}, {ItemType::I64, 8}, {ItemType::U64, 8}};
  for (const auto& [type, bytes] : numbers) {
    if (storage_->readItem(namespace_, type, key, number, bytes) == ESP_OK) return true;
  }
  return sizeOf(ItemType::SZ, key) > 0 || sizeOf(ItemType::BLOB, key) > 0;
}

std::size_t Preferences::sizeOf(ItemType type, const char* key) {
  std::size_t bytes = 0;
  if (storage_ == nullptr || storage_->getItemDataSize(namespace_, type, key, bytes) != ESP_OK) return 0;
  return bytes;
}

esp_err_t Preferences::readNumber(ItemType type, const char* key, void* value, std::size_t bytes) {
  return storage_ == nullptr ? ESP_FAIL : storage_->readItem(namespace_, type, key, value, bytes);
}

esp_err_t Preferences::writeNumber(ItemType type, const char* key, const void* value, std::size_t bytes) {
  return canWrite() ? storage_->writeItem(namespace_, type, key, value, bytes) : ESP_FAIL;
}

std::size_t Preferences::freeEntries() {
  nvs_stats_t stats;
  return nvs_get_stats(partition_.c_str(), &stats) == ESP_OK ? stats.free_entries : 0;
}

std::size_t Preferences::getBytesLength(const char* key) { return sizeOf(ItemType::BLOB, key); }

std::size_t Preferences::getBytes(const char* key, void* buffer, std::size_t capacity) {
  const auto bytes = getBytesLength(key);
  if (bytes == 0 || bytes > capacity) return 0;
  return storage_->readItem(namespace_, ItemType::BLOB, key, buffer, bytes) == ESP_OK ? bytes : 0;
}

std::size_t Preferences::putBytes(const char* key, const void* value, std::size_t length) {
  if (!canWrite()) return 0;
  return storage_->writeItem(namespace_, ItemType::BLOB, key, value, length) == ESP_OK ? length : 0;
}

String Preferences::getString(const char* key, const String& otherwise) {
  const auto bytes = sizeOf(ItemType::SZ, key);
  std::vector<char> text(bytes + 1, '\0');
  if (bytes == 0 || storage_->readItem(namespace_, ItemType::SZ, key, text.data(), bytes) != ESP_OK) return otherwise;
  return String(text.data());
}

std::size_t Preferences::putString(const char* key, const String& value) {
  if (!canWrite()) return 0;
  return storage_->writeItem(namespace_, ItemType::SZ, key, value.c_str(), value.length() + 1) == ESP_OK ? value.length()
                                                                                                       : 0;
}
