/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file test_main.c
 * @brief Host suite for addon_manager's pure parts: the manifest, the
 *        names, the PSRAM meter, the CPU window, the crash limit, the
 *        event-key pool, the timer wheel and the hooks (the manifest's
 *        hook keys, what fits, the names, the value cache, a rule's
 *        `with`, the action queue).
 */
#include "unity.h"

void test_manifest_full(void);
void test_manifest_defaults(void);
void test_manifest_unknown_keys_skipped(void);
void test_manifest_escapes(void);
void test_manifest_refusals(void);
void test_manifest_malformed(void);
void test_manifest_limits(void);
void test_manifest_permissions(void);
void test_names(void);
void test_mem_meter(void);
void test_cpu_limits_and_window(void);
void test_cpu_busy_own_time(void);
void test_deadline_more(void);
void test_crash_limit(void);
void test_key_pool(void);
void test_emit_rate(void);
void test_timers_order_and_ties(void);
void test_timers_periodic(void);
void test_timers_cancel_and_limits(void);
void test_timers_ids(void);
void test_hooks_manifest_full(void);
void test_hooks_manifest_none_and_empty(void);
void test_hooks_manifest_limits(void);
void test_hooks_manifest_refusals(void);
void test_hooks_manifest_setting_refusals(void);
void test_hooks_manifest_long_strings(void);
void test_hooks_fit_as_a_whole(void);
void test_hooks_names(void);
void test_hooks_value_cache(void);
void test_hooks_args_from_with(void);
/* test_hooks_text.c: an action argument's text, 255 bytes, a pool of 512 */
void test_hooks_text_whole_and_cut(void);
void test_hooks_text_cut_at_a_character(void);
void test_hooks_text_pool_limit(void);
void test_hooks_text_pool_edges(void);
void test_hooks_queue_states(void);
void test_hooks_action_reaches_a_live_run(void);
void test_hooks_full_queue_drops(void);
void test_hooks_stop_clears(void);
void test_hooks_http_part(void);
void test_hooks_manifest_settings_fit_a_save(void);
void test_hooks_setting_defaults(void);
void test_lib_crc(void);
void test_lib_ct_equal_and_audit(void);
void test_wire_varint(void);
void test_wire_fields(void);
void test_wire_fuzz(void);
void test_value_text_and_space(void);
void test_store_values(void);
void test_store_limits_and_load(void);
void test_sbuf_segments(void);
void test_sbuf_full(void);
void test_sbuf_fuzz(void);
void test_sbuf_txrate(void);
void test_sbuf_threads(void);
void test_logger_names(void);
void test_logger_name_table(void);
void test_logger_rate(void);
void test_sd_names(void);
void test_sd_admit(void);
void test_sd_accounting(void);
void test_sd_manifest_quota(void);
void test_logger_sd_permission_names(void);
void test_publish_permission_name(void);
void test_publish_ttl(void);
void test_publish_unit(void);
void test_publish_refusal_sentences(void);
void test_publish_name_list(void);
void test_publish_clear_all_on_stop(void);
void test_publish_rate(void);
void test_publish_note_prunes_gone_names(void);
void test_publish_unpublish_refusal(void);
void test_publish_over_rate_line(void);
void test_publish_over_rate_what(void);
void test_publish_unpublish_refusal_limited(void);
void test_uninstall_route(void);
void test_uninstall_query(void);
void test_uninstall_sentences(void);
void test_ui_route(void);
void test_ui_verdict(void);
void test_leftover_pick(void);
void test_settings_repair_clean_is_untouched(void);
void test_settings_repair_drops_undeclared_keys(void);
void test_settings_repair_puts_bad_values_back(void);
void test_settings_repair_one_item_at_a_time(void);
void test_disable_streak_trips_at_the_limit(void);
void test_disable_streak_resets_after_a_clean_run(void);
void test_disable_streak_zero_is_off(void);
void test_disable_streak_and_the_old_limit(void);
void test_disable_flag_text(void);
void test_disable_flag_read_at_boot(void);
void test_disable_reason_names(void);
void test_disable_plan_disable(void);
void test_disable_plan_enable(void);
void test_disable_plan_refusals(void);
void test_disable_op_json(void);
void test_disable_routes(void);
void test_disable_audit_detail(void);
void test_disable_list_fields(void);
void test_disable_state_names(void);
void test_disable_judge_replaces_the_old_limit(void);
void test_disable_judge_zero_keeps_the_old_limit(void);
void test_disable_plan_going_off(void);
void test_disable_audit_failures(void);
void test_disable_list_restart_and_streak(void);
void test_disable_flag_keeps_total_and_streak_apart(void);
void test_disable_list_flag_on_a_refused_addon(void);
void test_restart_allowed_states(void);
void test_restart_refuses_a_turned_off_one(void);
void test_restart_refuses_a_removed_one(void);
void test_restart_refuses_a_replaced_folder(void);
void test_restart_refuses_one_never_started(void);
void test_restart_refuses_while_halted_for_sleep(void);
void test_restart_every_state_has_one_answer(void);
void test_restart_route_audit_and_answer(void);
void test_restart_refuses_while_a_sleep_stop_waits(void);
void test_restart_failed_text(void);
void test_restart_list_field(void);
void test_wca_fields_name_of_100_bytes(void);
void test_wca_fields_nul_in_the_name(void);
void test_wca_fields_size_forms(void);
void test_wca_fields_install_sentences(void);
void test_wca_valid_in_any_pieces(void);
void test_wca_dot_slash_and_gnu_magic(void);
void test_wca_the_end(void);
void test_wca_max_is_a_whole_record(void);
void test_wca_header_refusals(void);
void test_wca_type_refusals(void);
void test_wca_name_refusals(void);
void test_wca_order_duplicates_count(void);
void test_wca_size_caps(void);
void test_wca_cut_packages(void);
void test_wca_main_file(void);
void test_wca_callbacks_refuse(void);
void test_wca_firmware(void);
void test_wca_route(void);
void test_wca_package_names(void);
void test_wca_install_text(void);
void test_wca_answer(void);
void test_wca_recover_action_table(void);
void test_wca_recover_action_impossible(void);
void test_wca_replaced_sentence(void);
void test_wca_unfinished_sentences(void);

void test_ble_parse_every_type(void);
void test_ble_parse_128_and_lists(void);
void test_ble_parse_malformed(void);
void test_ble_parse_oversize_and_limits(void);
void test_ble_uuid_text(void);
void test_ble_filter_matching(void);
void test_ble_filter_no_data(void);
void test_ble_permissions(void);
void test_ble_list_fields(void);
void test_ble_queue_order_and_latest(void);
void test_ble_queue_full_drops(void);
void test_ble_queue_order_survives_a_wrap(void);
void test_ble_rate_limit(void);
void test_ble_rate_bounds(void);
void test_ble_state_coalescing(void);
void test_ble_scan_alive(void);
void test_ble_options(void);
void test_ble_refusal_lines_whole(void);
void test_share_resolve_defaults(void);
void test_share_merge_union(void);
void test_share_join_leave_restarts(void);
void test_share_software_dup(void);
void test_share_seen_set_full(void);
void test_share_cap_and_sentences(void);
void test_share_each_filter_gets_its_matches(void);
void test_share_tables_are_apart(void);
void test_share_refused_join_keeps_the_charge(void);
void test_share_failed_join(void);
void test_share_seen_once_per_controller_scan(void);
void test_check_manifest_default_counts_as_scan(void);
void test_check_manifest_block_values(void);
void test_check_manifest_refusals(void);
void test_check_manifest_block_and_permission_agree(void);
void test_check_clean_combination(void);
void test_check_row_bluetooth_off(void);
void test_check_row_lean_profile(void);
void test_check_row_too_many_scanners(void);
void test_check_row_ap_exclusive(void);
void test_check_rows_together_and_limits(void);
void test_check_worst_case_text_whole(void);
void test_check_levels_and_states(void);
void test_check_json(void);
void test_conn_every_timing(void);
void test_conn_lease_end(void);
void test_conn_gate(void);
void test_conn_down_reason(void);
void test_conn_fail_text(void);
void test_conn_value_cut(void);
void test_conn_queue_order_and_wrap(void);
void test_conn_queue_notify_replace(void);
void test_conn_queue_make_room_and_full(void);
void test_conn_ops_table(void);
void test_conn_subscriptions(void);
void test_conn_type_hints(void);
void test_conn_options(void);
void test_conn_keys(void);
void test_conn_permission(void);
void test_conn_manifest_modes_and_defaults(void);
void test_conn_manifest_refusals(void);
void test_conn_check_clean_and_off(void);
void test_conn_check_lean_and_ap(void);
void test_conn_check_long_rows(void);
void test_conn_check_all_rows_fit(void);
void test_conn_list_fields(void);

void setUp(void)
{
}

void tearDown(void)
{
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_manifest_full);
    RUN_TEST(test_manifest_defaults);
    RUN_TEST(test_manifest_unknown_keys_skipped);
    RUN_TEST(test_manifest_escapes);
    RUN_TEST(test_manifest_refusals);
    RUN_TEST(test_manifest_malformed);
    RUN_TEST(test_manifest_limits);
    RUN_TEST(test_manifest_permissions);
    RUN_TEST(test_names);
    RUN_TEST(test_mem_meter);
    RUN_TEST(test_cpu_limits_and_window);
    RUN_TEST(test_cpu_busy_own_time);
    RUN_TEST(test_deadline_more);
    RUN_TEST(test_crash_limit);
    RUN_TEST(test_key_pool);
    RUN_TEST(test_emit_rate);
    RUN_TEST(test_timers_order_and_ties);
    RUN_TEST(test_timers_periodic);
    RUN_TEST(test_timers_cancel_and_limits);
    RUN_TEST(test_timers_ids);
    RUN_TEST(test_hooks_manifest_full);
    RUN_TEST(test_hooks_manifest_none_and_empty);
    RUN_TEST(test_hooks_manifest_limits);
    RUN_TEST(test_hooks_manifest_refusals);
    RUN_TEST(test_hooks_manifest_setting_refusals);
    RUN_TEST(test_hooks_manifest_long_strings);
    RUN_TEST(test_hooks_manifest_settings_fit_a_save);
    RUN_TEST(test_hooks_fit_as_a_whole);
    RUN_TEST(test_hooks_names);
    RUN_TEST(test_hooks_value_cache);
    RUN_TEST(test_hooks_args_from_with);
    RUN_TEST(test_hooks_text_whole_and_cut);
    RUN_TEST(test_hooks_text_cut_at_a_character);
    RUN_TEST(test_hooks_text_pool_limit);
    RUN_TEST(test_hooks_text_pool_edges);
    RUN_TEST(test_hooks_queue_states);
    RUN_TEST(test_hooks_action_reaches_a_live_run);
    RUN_TEST(test_hooks_full_queue_drops);
    RUN_TEST(test_hooks_stop_clears);
    RUN_TEST(test_hooks_http_part);
    RUN_TEST(test_hooks_setting_defaults);
    RUN_TEST(test_lib_crc);
    RUN_TEST(test_lib_ct_equal_and_audit);
    RUN_TEST(test_wire_varint);
    RUN_TEST(test_wire_fields);
    RUN_TEST(test_wire_fuzz);
    RUN_TEST(test_value_text_and_space);
    RUN_TEST(test_store_values);
    RUN_TEST(test_store_limits_and_load);
    RUN_TEST(test_sbuf_segments);
    RUN_TEST(test_sbuf_full);
    RUN_TEST(test_sbuf_fuzz);
    RUN_TEST(test_sbuf_txrate);
    RUN_TEST(test_sbuf_threads);
    RUN_TEST(test_logger_names);
    RUN_TEST(test_logger_name_table);
    RUN_TEST(test_logger_rate);
    RUN_TEST(test_sd_names);
    RUN_TEST(test_sd_admit);
    RUN_TEST(test_sd_accounting);
    RUN_TEST(test_sd_manifest_quota);
    RUN_TEST(test_logger_sd_permission_names);
    RUN_TEST(test_publish_permission_name);
    RUN_TEST(test_publish_ttl);
    RUN_TEST(test_publish_unit);
    RUN_TEST(test_publish_refusal_sentences);
    RUN_TEST(test_publish_name_list);
    RUN_TEST(test_publish_clear_all_on_stop);
    RUN_TEST(test_publish_rate);
    RUN_TEST(test_publish_note_prunes_gone_names);
    RUN_TEST(test_publish_unpublish_refusal);
    RUN_TEST(test_publish_over_rate_line);
    RUN_TEST(test_publish_over_rate_what);
    RUN_TEST(test_publish_unpublish_refusal_limited);
    RUN_TEST(test_uninstall_route);
    RUN_TEST(test_uninstall_query);
    RUN_TEST(test_uninstall_sentences);
    RUN_TEST(test_ui_route);
    RUN_TEST(test_ui_verdict);
    RUN_TEST(test_leftover_pick);
    RUN_TEST(test_settings_repair_clean_is_untouched);
    RUN_TEST(test_settings_repair_drops_undeclared_keys);
    RUN_TEST(test_settings_repair_puts_bad_values_back);
    RUN_TEST(test_settings_repair_one_item_at_a_time);
    RUN_TEST(test_disable_streak_trips_at_the_limit);
    RUN_TEST(test_disable_streak_resets_after_a_clean_run);
    RUN_TEST(test_disable_streak_zero_is_off);
    RUN_TEST(test_disable_streak_and_the_old_limit);
    RUN_TEST(test_disable_flag_text);
    RUN_TEST(test_disable_flag_read_at_boot);
    RUN_TEST(test_disable_reason_names);
    RUN_TEST(test_disable_plan_disable);
    RUN_TEST(test_disable_plan_enable);
    RUN_TEST(test_disable_plan_refusals);
    RUN_TEST(test_disable_op_json);
    RUN_TEST(test_disable_routes);
    RUN_TEST(test_disable_audit_detail);
    RUN_TEST(test_disable_list_fields);
    RUN_TEST(test_disable_state_names);
    RUN_TEST(test_disable_judge_replaces_the_old_limit);
    RUN_TEST(test_disable_judge_zero_keeps_the_old_limit);
    RUN_TEST(test_disable_plan_going_off);
    RUN_TEST(test_disable_audit_failures);
    RUN_TEST(test_disable_list_restart_and_streak);
    RUN_TEST(test_disable_flag_keeps_total_and_streak_apart);
    RUN_TEST(test_disable_list_flag_on_a_refused_addon);
    RUN_TEST(test_restart_allowed_states);
    RUN_TEST(test_restart_refuses_a_turned_off_one);
    RUN_TEST(test_restart_refuses_a_removed_one);
    RUN_TEST(test_restart_refuses_a_replaced_folder);
    RUN_TEST(test_restart_refuses_one_never_started);
    RUN_TEST(test_restart_refuses_while_halted_for_sleep);
    RUN_TEST(test_restart_every_state_has_one_answer);
    RUN_TEST(test_restart_route_audit_and_answer);
    RUN_TEST(test_restart_refuses_while_a_sleep_stop_waits);
    RUN_TEST(test_restart_failed_text);
    RUN_TEST(test_restart_list_field);
    RUN_TEST(test_ble_parse_every_type);
    RUN_TEST(test_ble_parse_128_and_lists);
    RUN_TEST(test_ble_parse_malformed);
    RUN_TEST(test_ble_parse_oversize_and_limits);
    RUN_TEST(test_ble_uuid_text);
    RUN_TEST(test_ble_filter_matching);
    RUN_TEST(test_ble_filter_no_data);
    RUN_TEST(test_ble_permissions);
    RUN_TEST(test_ble_list_fields);
    RUN_TEST(test_ble_queue_order_and_latest);
    RUN_TEST(test_ble_queue_full_drops);
    RUN_TEST(test_ble_queue_order_survives_a_wrap);
    RUN_TEST(test_ble_rate_limit);
    RUN_TEST(test_ble_rate_bounds);
    RUN_TEST(test_ble_state_coalescing);
    RUN_TEST(test_ble_scan_alive);
    RUN_TEST(test_ble_options);
    RUN_TEST(test_ble_refusal_lines_whole);
    RUN_TEST(test_share_resolve_defaults);
    RUN_TEST(test_share_merge_union);
    RUN_TEST(test_share_join_leave_restarts);
    RUN_TEST(test_share_software_dup);
    RUN_TEST(test_share_seen_set_full);
    RUN_TEST(test_share_cap_and_sentences);
    RUN_TEST(test_share_each_filter_gets_its_matches);
    RUN_TEST(test_share_tables_are_apart);
    RUN_TEST(test_share_refused_join_keeps_the_charge);
    RUN_TEST(test_share_failed_join);
    RUN_TEST(test_share_seen_once_per_controller_scan);
    RUN_TEST(test_check_manifest_default_counts_as_scan);
    RUN_TEST(test_check_manifest_block_values);
    RUN_TEST(test_check_manifest_refusals);
    RUN_TEST(test_check_manifest_block_and_permission_agree);
    RUN_TEST(test_check_clean_combination);
    RUN_TEST(test_check_row_bluetooth_off);
    RUN_TEST(test_check_row_lean_profile);
    RUN_TEST(test_check_row_too_many_scanners);
    RUN_TEST(test_check_row_ap_exclusive);
    RUN_TEST(test_check_rows_together_and_limits);
    RUN_TEST(test_check_worst_case_text_whole);
    RUN_TEST(test_check_levels_and_states);
    RUN_TEST(test_check_json);
    RUN_TEST(test_conn_every_timing);
    RUN_TEST(test_conn_lease_end);
    RUN_TEST(test_conn_gate);
    RUN_TEST(test_conn_down_reason);
    RUN_TEST(test_conn_fail_text);
    RUN_TEST(test_conn_value_cut);
    RUN_TEST(test_conn_queue_order_and_wrap);
    RUN_TEST(test_conn_queue_notify_replace);
    RUN_TEST(test_conn_queue_make_room_and_full);
    RUN_TEST(test_conn_ops_table);
    RUN_TEST(test_conn_subscriptions);
    RUN_TEST(test_conn_type_hints);
    RUN_TEST(test_conn_options);
    RUN_TEST(test_conn_keys);
    RUN_TEST(test_conn_permission);
    RUN_TEST(test_conn_manifest_modes_and_defaults);
    RUN_TEST(test_conn_manifest_refusals);
    RUN_TEST(test_conn_check_clean_and_off);
    RUN_TEST(test_conn_check_lean_and_ap);
    RUN_TEST(test_conn_check_long_rows);
    RUN_TEST(test_conn_check_all_rows_fit);
    RUN_TEST(test_conn_list_fields);
    RUN_TEST(test_wca_fields_name_of_100_bytes);
    RUN_TEST(test_wca_fields_nul_in_the_name);
    RUN_TEST(test_wca_fields_size_forms);
    RUN_TEST(test_wca_fields_install_sentences);
    RUN_TEST(test_wca_valid_in_any_pieces);
    RUN_TEST(test_wca_dot_slash_and_gnu_magic);
    RUN_TEST(test_wca_the_end);
    RUN_TEST(test_wca_max_is_a_whole_record);
    RUN_TEST(test_wca_header_refusals);
    RUN_TEST(test_wca_type_refusals);
    RUN_TEST(test_wca_name_refusals);
    RUN_TEST(test_wca_order_duplicates_count);
    RUN_TEST(test_wca_size_caps);
    RUN_TEST(test_wca_cut_packages);
    RUN_TEST(test_wca_main_file);
    RUN_TEST(test_wca_callbacks_refuse);
    RUN_TEST(test_wca_firmware);
    RUN_TEST(test_wca_route);
    RUN_TEST(test_wca_package_names);
    RUN_TEST(test_wca_install_text);
    RUN_TEST(test_wca_answer);
    RUN_TEST(test_wca_recover_action_table);
    RUN_TEST(test_wca_recover_action_impossible);
    RUN_TEST(test_wca_replaced_sentence);
    RUN_TEST(test_wca_unfinished_sentences);
    UNITY_END();
}
