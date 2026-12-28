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
 * @file test_call.c
 * @brief event_manager_call_action() (2026-12-28): an unknown action, one
 *        without any_task (default deny), one with it that gets `with`
 *        through and a "script" trigger, a NULL `with`, and the bad
 *        arguments.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "event_manager_private.h"

static int s_runs;
static int s_n;
static char s_to[32];
static char s_source[16];
static esp_err_t s_result;

static esp_err_t run_record(const cJSON *with, const em_event_t *trigger)
{
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(with, "to");

    s_runs++;
    s_n = cJSON_GetArraySize(with);
    snprintf(s_to, sizeof(s_to), "%s", cJSON_IsString(to) ? to->valuestring : "-");
    snprintf(s_source, sizeof(s_source), "%s", trigger ? trigger->source : "NULL");
    return s_result;
}

static void test_call_refusals(void)
{
    em_action_t closed = { .name = "calltest.closed", .run = run_record };
    em_action_t open = { .name = "calltest.open", .run = run_record,
                         .any_task = true };
    cJSON *with = cJSON_CreateObject();
    cJSON *list = cJSON_CreateArray();

    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_action(&closed));
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_register_action(&open));
    s_runs = 0;

    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND,
                      event_manager_call_action("calltest.nope", with));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED,
                      event_manager_call_action("calltest.closed", with));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, event_manager_call_action(NULL, with));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      event_manager_call_action("calltest.open", list));
    TEST_ASSERT_EQUAL(0, s_runs);       /* none of them ran the action */
    cJSON_Delete(with);
    cJSON_Delete(list);
}

static void test_call_runs_with_any_task(void)
{
    cJSON *with = cJSON_Parse("{\"to\":\"!a1b2\",\"text\":\"SOC 71%\"}");

    s_runs = 0;
    s_result = ESP_OK;
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_call_action("calltest.open", with));
    TEST_ASSERT_EQUAL(1, s_runs);
    TEST_ASSERT_EQUAL(2, s_n);
    TEST_ASSERT_EQUAL_STRING("!a1b2", s_to);
    TEST_ASSERT_EQUAL_STRING("script", s_source);

    /* the action's own error comes back; `with` is still the caller's */
    s_result = ESP_ERR_TIMEOUT;
    TEST_ASSERT_EQUAL(ESP_ERR_TIMEOUT,
                      event_manager_call_action("calltest.open", with));
    TEST_ASSERT_EQUAL_STRING("!a1b2",
        cJSON_GetObjectItemCaseSensitive(with, "to")->valuestring);
    cJSON_Delete(with);
    s_result = ESP_OK;
}

static void test_call_null_with_is_empty(void)
{
    s_runs = 0;
    s_n = -1;
    TEST_ASSERT_EQUAL(ESP_OK, event_manager_call_action("calltest.open", NULL));
    TEST_ASSERT_EQUAL(1, s_runs);
    TEST_ASSERT_EQUAL(0, s_n);
    TEST_ASSERT_EQUAL_STRING("-", s_to);
}

void run_call_tests(void)
{
    RUN_TEST(test_call_refusals);
    RUN_TEST(test_call_runs_with_any_task);
    RUN_TEST(test_call_null_with_is_empty);
}
