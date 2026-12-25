// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include "host_firmware_slots.h"

#include "Update.h"
#include "esp_ota_ops.h"
#include "host_tasks.h"

namespace {

HostFirmwareSlots current;
const esp_partition_t kPartitions[2] = {{0x10000, HostFirmwareSlots::kSlotBytes},
                                        {0x310000, HostFirmwareSlots::kSlotBytes}};

HostFirmwareSlots::Slot& slotOf(const esp_partition_t* partition) {
  return current.slots[partition == &kPartitions[1] ? 1 : 0];
}

// Without a record of its own, the bootloader does not know this slot.
esp_err_t changeRecord(int slot, HostFirmwareSlots::State state) {
  ++current.recordErases;
  const char outcome = current.recordChanges.empty() ? '.' : current.recordChanges.front();
  if (!current.recordChanges.empty()) current.recordChanges.erase(0, 1);
  if (outcome == 'e') return ESP_FAIL;
  const bool written = outcome == '.';
  current.slots[slot].state = written ? state : HostFirmwareSlots::State::Empty;
  current.next = written ? slot : 1 - slot;
  return written ? ESP_OK : ESP_FAIL;
}

}  // namespace

UpdateClass Update;

HostFirmwareSlots& hostFirmwareSlots() { return current; }
void resetHostFirmwareSlots() { current = HostFirmwareSlots(); }

void HostFirmwareSlots::boot() {
  writing = false;
  if (slots[next].state == State::PendingVerify) {
    slots[next].state = State::Invalid;
    next = 1 - next;
  }
  running = next;
  // The bootloader starts the slot also when it cannot write this down (bootloader_utility.c).
  if (slots[running].state == State::New) changeRecord(running, State::PendingVerify);
}

bool UpdateClass::begin(std::size_t size, int) {
  if (current.failBegin || size == 0 || size > HostFirmwareSlots::kSlotBytes) return false;
  current.slots[current.other()] = {};
  current.slots[current.other()].library = current.offeredLibrary;
  current.expectedBytes = size;
  current.writing = true;
  return true;
}

std::size_t UpdateClass::write(uint8_t* bytes, std::size_t length) {
  if (!current.writing) return 0;
  current.slots[current.other()].image.append(reinterpret_cast<const char*>(bytes), length);
  return length;
}

bool UpdateClass::end() {
  auto& slot = current.slots[current.other()];
  const bool complete = current.writing && slot.image.size() == current.expectedBytes && !current.failEnd;
  current.writing = false;
  if (!complete) return false;
  slot.state = HostFirmwareSlots::State::New;
  current.next = current.other();
  return true;
}

void UpdateClass::abort() { current.writing = false; }

const esp_partition_t* esp_ota_get_running_partition() { return &kPartitions[current.running]; }
const esp_partition_t* esp_ota_get_next_update_partition(const esp_partition_t*) {
  return &kPartitions[current.other()];
}

const esp_partition_t* esp_ota_get_last_invalid_partition() {
  for (int index = 0; index < 2; ++index) {
    if (current.slots[index].state == HostFirmwareSlots::State::Invalid) return &kPartitions[index];
  }
  return nullptr;
}

esp_err_t esp_ota_get_state_partition(const esp_partition_t* partition, esp_ota_img_states_t* state) {
  if (current.failRecordReads > 0) {
    --current.failRecordReads;
    return ESP_ERR_NOT_FOUND;
  }
  if (slotOf(partition).state == HostFirmwareSlots::State::Empty) return ESP_ERR_NOT_FOUND;
  const auto stored = slotOf(partition).state;
  *state = stored == HostFirmwareSlots::State::PendingVerify ? ESP_OTA_IMG_PENDING_VERIFY
           : stored == HostFirmwareSlots::State::New         ? ESP_OTA_IMG_NEW
                                                             : ESP_OTA_IMG_VALID;
  return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  // The bootloader's choice counts, which may be the other slot by now.
  return changeRecord(current.next, HostFirmwareSlots::State::Valid);
}

esp_err_t esp_ota_set_boot_partition(const esp_partition_t* partition) {
  return changeRecord(partition == &kPartitions[1] ? 1 : 0, HostFirmwareSlots::State::New);
}

esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() {
  current.slots[current.running].state = HostFirmwareSlots::State::Invalid;
  current.next = current.other();
  host_tasks::stopChip(host_tasks::ChipStop::Rollback);
}
