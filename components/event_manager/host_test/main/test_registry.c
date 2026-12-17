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
 * @file test_registry.c
 * @brief event_manager_room() and event_manager_name_used() over the real
 *        registries (event_manager_registry.c): what is free as entries
 *        are added, and the name space a name claims: a source, a status,
 *        an action or value of that name, or one under "<name>." (so
 *        "time" is taken by "time.iso" but not by "time_x").
 */
#include <stdint.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "event_manager_private.h"

/* ---- what event_manager_registry.c needs of the target (event_manager_
 *      reapply's clock) --------------------------------------------------- */

int64_t esp_timer_get_time(void) { return 0; }

/* the registry's counts (declared for the target's JSON builders only) */
int em_source_count(void);
int em_action_count(void);
int em_value_count(void);

static esp_err_t run_nothing(const cJSON *with, const em_event_t *trigger)
{
    (void)with;
    (void)trigger;
    return ESP_OK;
}

static esp_err_t read_nothing(const char *name, char *out, size_t len)
{
    (void)name;
    (void)out;
    (void)len;
    return ESP_ERR_NOT_FOUND;
}

static bool status_off(void) { return false; }

static void test_room_counts_down(void)
{
    event_manager_room_t a;
    event_manager_room_t b;

    event_manager_room(&a);
    TEST_ASSERT_EQUAL_UINT16(EM_SOURCES_MAX - em_source_count(), a.sources);
    TEST_ASSERT_EQUAL_UINT16(EM_ACTIONS_MAX - em_action_count(), a.actions);
    TEST_ASSERT_EQUAL_UINT16(EM_VALUES_MAX - em_value_count(), a.values);
    TEST_ASSERT_EQUAL_UINT16(EM_STATUS_MAX - em_status_count(), a.statuses);

    em_source_decl_t src = { .source = "roomtest", .name = "tick" };
    em_action_t act = { .name = "roomtest.go", .run = run_nothing };

    TEST_ASSERT_EQUAL(ESP_OK, event_manager_declare_source(&src));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_action(&act));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_value("roomtest.",
                                                           read_nothing));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("roomtest", "Room test",
                                            status_off));

    event_manager_room(&b);
    TEST_ASSERT_EQUAL_UINT16(a.sources - 1, b.sources);
    TEST_ASSERT_EQUAL_UINT16(a.actions - 1, b.actions);
    TEST_ASSERT_EQUAL_UINT16(a.values - 1, b.values);
    TEST_ASSERT_EQUAL_UINT16(a.statuses - 1, b.statuses);

    event_manager_room(NULL); /* no crash */
}

static void test_room_reaches_zero(void)
{
    event_manager_room_t r;
    em_action_t act = { .name = "fill.x", .run = run_nothing };

    event_manager_room(&r);

    for (uint16_t i = 0; i < r.actions; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_action(&act));
    }

    event_manager_room(&r);
    TEST_ASSERT_EQUAL_UINT16(0, r.actions);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, event_manager_register_action(&act));
    event_manager_room(&r);
    TEST_ASSERT_EQUAL_UINT16(0, r.actions);
}

static void test_name_used_exact_and_space(void)
{
    em_source_decl_t src = { .source = "gpsx", .name = "fix" };
    em_action_t act = { .name = "lampx.on", .run = run_nothing };

    TEST_ASSERT_EQUAL(ESP_OK, event_manager_declare_source(&src));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_action(&act));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_value("time.iso",
                                                           read_nothing));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_value("clockx.",
                                                           read_nothing));
    TEST_ASSERT_EQUAL(ESP_OK, em_status_add("wifix", "Wi-Fi x", status_off));

    /* a source and a status: their name exactly */
    TEST_ASSERT_TRUE(event_manager_name_used("gpsx"));
    TEST_ASSERT_TRUE(event_manager_name_used("wifix"));
    TEST_ASSERT_FALSE(event_manager_name_used("gps"));
    TEST_ASSERT_FALSE(event_manager_name_used("wifi_x"));

    /* a value: the name itself, or the space before its first '.' */
    TEST_ASSERT_TRUE(event_manager_name_used("time"));
    TEST_ASSERT_TRUE(event_manager_name_used("time.iso"));
    TEST_ASSERT_FALSE(event_manager_name_used("time_x"));
    TEST_ASSERT_FALSE(event_manager_name_used("tim"));
    TEST_ASSERT_FALSE(event_manager_name_used("time.is"));

    /* an action: the space before its first '.' */
    TEST_ASSERT_TRUE(event_manager_name_used("lampx"));
    TEST_ASSERT_TRUE(event_manager_name_used("lampx.on"));
    TEST_ASSERT_FALSE(event_manager_name_used("lamp"));
    TEST_ASSERT_FALSE(event_manager_name_used("lampx_on"));

    /* a value prefix "clockx.": its id */
    TEST_ASSERT_TRUE(event_manager_name_used("clockx"));
    TEST_ASSERT_FALSE(event_manager_name_used("clock"));
    TEST_ASSERT_FALSE(event_manager_name_used("clockx_2"));

    /* nothing, and the empty name */
    TEST_ASSERT_FALSE(event_manager_name_used("nobody"));
    TEST_ASSERT_FALSE(event_manager_name_used(""));
    TEST_ASSERT_FALSE(event_manager_name_used(NULL));
}

void run_registry_tests(void)
{
    RUN_TEST(test_name_used_exact_and_space);
    RUN_TEST(test_room_counts_down);
    RUN_TEST(test_room_reaches_zero);
}
