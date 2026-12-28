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
 * @file test_action.c
 * @brief action()'s warning lines (2026-12-28), the three exact sentences.
 *        The binding itself needs the Berry VM and the event manager and is
 *        not hosted: only this pure part (script_engine_action_core.c) is.
 */
#include <string.h>

#include "unity.h"

#include "script_engine_action_core.h"

void test_action_warnings(void)
{
    char line[96];

    se_action_warning("meshtastic.send", ESP_ERR_NOT_FOUND, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(meshtastic.send): no such action, or its "
                             "add-on has no handler for it", line);
    se_action_warning("a.b", ESP_ERR_INVALID_STATE, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(a.b): its add-on is not running", line);
    se_action_warning("a.b", ESP_ERR_NO_MEM, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(a.b): the action queue is full, or out of "
                             "memory", line);
    se_action_warning("obd.request", ESP_ERR_NOT_SUPPORTED, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(obd.request): not callable from a script", line);
    se_action_warning("a.b", ESP_ERR_TIMEOUT, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(a.b) failed (ESP_ERR_TIMEOUT)", line);
    se_action_warning("a.b", ESP_FAIL, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(a.b) failed (ESP_FAIL)", line);
}

void test_action_warning_is_cut_to_the_buffer(void)
{
    char line[12];

    se_action_warning("meshtastic.send", ESP_ERR_NOT_FOUND, line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(mesh", line);
    se_action_warning("x", ESP_FAIL, NULL, 0);          /* no crash */
}

void test_action_rate_limit(void)
{
    se_action_rate_t st = { 0 };
    char line[96];

    /* 4 pass in a window, the 5th and 6th are refused */
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, 5000));
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, 5100));
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, 5200));
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, 5999));
    TEST_ASSERT_FALSE(se_action_rate_ok(&st, 5999));
    TEST_ASSERT_FALSE(se_action_rate_ok(&st, 5999));

    /* the window is 1000 ms from its first call: a new one passes again */
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, 6000));
    TEST_ASSERT_EQUAL(1, st.n);

    se_action_limit_warning("meshtastic.send", line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("action(meshtastic.send): too many calls (4 a "
                             "second)", line);
}

void test_action_rate_limit_millis_wrap(void)
{
    se_action_rate_t st = { 0 };
    uint32_t t = 0xFFFFFF00u;       /* the counter wraps within the window */

    for (int i = 0; i < 4; i++)
    {
        TEST_ASSERT_TRUE(se_action_rate_ok(&st, t + (uint32_t)i * 100));
    }

    TEST_ASSERT_FALSE(se_action_rate_ok(&st, t + 400));  /* past 0: same window */
    TEST_ASSERT_TRUE(se_action_rate_ok(&st, t + 1000));
}
