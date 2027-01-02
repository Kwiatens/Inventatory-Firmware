// SPDX-FileCopyrightText: 2026 Paweł Kwiatkowski
// SPDX-License-Identifier: GPL-3.0-only

// Host-only Unity session; main.cpp calls runHostSuite().
#include <unity.h>

void test_nvs_shim_enforces_namespace_length();
void test_nvs_shim_read_only_begin_needs_existing_namespace();
void test_nvs_shim_enforces_key_length();
void test_nvs_shim_length_query_is_zero_when_buffer_is_too_small();
void test_nvs_shim_power_cut_fails_every_later_write();
void test_nvs_shim_reboot_keeps_stored_values();
void test_nvs_shim_namespaces_are_isolated();
void test_nvs_shim_free_entries_track_writes();
void test_nvs_shim_a_lost_page_looks_empty_until_the_partition_is_opened_again();
void test_nvs_shim_a_late_write_shows_up_after_a_restart();
void test_host_the_lcd_receives_every_byte_as_it_was_sent();
void test_host_the_lcd_never_sees_data_change_while_the_clock_is_up();
void test_host_the_lcd_gets_time_for_every_edge();
void test_host_only_the_bytes_for_the_lcd_go_past_u8g2();
void test_host_a_text_is_as_wide_as_on_the_display();
void test_host_the_first_answer_ends_the_search();
void test_host_finds_every_address_of_every_pc();
void test_host_takes_a_few_addresses_of_each_pc();
void test_host_a_pc_without_a_port_does_not_hide_the_others();
void test_host_the_module_setup_goes_on_after_a_good_answer();
void test_host_a_damaged_answer_of_the_module_does_not_count();
void test_host_an_answer_that_is_too_long_is_dropped();
void test_host_a_late_answer_does_not_count_as_the_settings();
void test_host_every_explained_code_has_a_qr_code();
void runHostOutboxDurabilityTests();
void runHostOutboxRecoveryTests();
void runHostOutboxMigrationTests();
void runHostOutboxMoveTests();
void runHostSetupStateTests();
void runHostClientFramingTests();
void runHostBatteryStateTests();
void runHostDeviceSettingsTests();

void runHostSuite() {
  UNITY_BEGIN();
  RUN_TEST(test_nvs_shim_enforces_namespace_length);
  RUN_TEST(test_nvs_shim_read_only_begin_needs_existing_namespace);
  RUN_TEST(test_nvs_shim_enforces_key_length);
  RUN_TEST(test_nvs_shim_length_query_is_zero_when_buffer_is_too_small);
  RUN_TEST(test_nvs_shim_power_cut_fails_every_later_write);
  RUN_TEST(test_nvs_shim_reboot_keeps_stored_values);
  RUN_TEST(test_nvs_shim_namespaces_are_isolated);
  RUN_TEST(test_nvs_shim_free_entries_track_writes);
  RUN_TEST(test_nvs_shim_a_lost_page_looks_empty_until_the_partition_is_opened_again);
  RUN_TEST(test_nvs_shim_a_late_write_shows_up_after_a_restart);
  RUN_TEST(test_host_the_lcd_receives_every_byte_as_it_was_sent);
  RUN_TEST(test_host_the_lcd_never_sees_data_change_while_the_clock_is_up);
  RUN_TEST(test_host_the_lcd_gets_time_for_every_edge);
  RUN_TEST(test_host_only_the_bytes_for_the_lcd_go_past_u8g2);
  RUN_TEST(test_host_a_text_is_as_wide_as_on_the_display);
  RUN_TEST(test_host_the_first_answer_ends_the_search);
  RUN_TEST(test_host_finds_every_address_of_every_pc);
  RUN_TEST(test_host_takes_a_few_addresses_of_each_pc);
  RUN_TEST(test_host_a_pc_without_a_port_does_not_hide_the_others);
  RUN_TEST(test_host_the_module_setup_goes_on_after_a_good_answer);
  RUN_TEST(test_host_a_damaged_answer_of_the_module_does_not_count);
  RUN_TEST(test_host_an_answer_that_is_too_long_is_dropped);
  RUN_TEST(test_host_a_late_answer_does_not_count_as_the_settings);
  RUN_TEST(test_host_every_explained_code_has_a_qr_code);
  runHostOutboxDurabilityTests();
  runHostOutboxRecoveryTests();
  runHostOutboxMigrationTests();
  runHostOutboxMoveTests();
  runHostSetupStateTests();
  runHostClientFramingTests();
  runHostBatteryStateTests();
  runHostDeviceSettingsTests();
  UNITY_END();
}
