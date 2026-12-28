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
    TEST_ASSERT_EQUAL_STRING("action(meshtastic.send): no such action", line);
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
