// Inventatory Scan R1
// Tests how the settings of the scanner are read from flash and saved.
//
// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

#include <unity.h>

#include "Preferences.h"
#include "storage/device_settings_store.h"

using namespace inventatory_scan;

void runHostDeviceSettingsTests();

void test_host_the_contrast_is_read_from_flash_once() {
  DeviceSettingsStore settings;
  TEST_ASSERT_TRUE(settings.begin());
  TEST_ASSERT_TRUE(settings.saveContrast(20));
  const auto before = host_nvs::reads();
  TEST_ASSERT_EQUAL_UINT8(20, settings.contrast());
  TEST_ASSERT_EQUAL_INT(1, static_cast<int>(host_nvs::reads() - before));
}

void runHostDeviceSettingsTests() { RUN_TEST(test_host_the_contrast_is_read_from_flash_once); }
