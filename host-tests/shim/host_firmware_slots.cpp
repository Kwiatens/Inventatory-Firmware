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
  if (slots[next].state == State::New) slots[next].state = State::PendingVerify;
  running = next;
}

bool UpdateClass::begin(std::size_t size, int) {
  if (current.failBegin || size == 0 || size > HostFirmwareSlots::kSlotBytes) return false;
  current.slots[current.other()] = {};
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
  *state = slotOf(partition).state == HostFirmwareSlots::State::PendingVerify ? ESP_OTA_IMG_PENDING_VERIFY
                                                                             : ESP_OTA_IMG_VALID;
  return ESP_OK;
}

esp_err_t esp_ota_mark_app_valid_cancel_rollback() {
  current.slots[current.running].state = HostFirmwareSlots::State::Valid;
  return ESP_OK;
}

esp_err_t esp_ota_mark_app_invalid_rollback_and_reboot() {
  current.slots[current.running].state = HostFirmwareSlots::State::Invalid;
  current.next = current.other();
  host_tasks::stopChip(host_tasks::ChipStop::Rollback);
}
