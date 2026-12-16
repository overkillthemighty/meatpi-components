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
 * @file test_value.c
 * @brief setvalue() ttl rule (2026-12-16): 0 and the range, the clamp above
 *        86400, and the refusal of a negative with its exact sentence.
 */
#include <stdint.h>

#include "unity.h"

#include "script_engine_value_core.h"

void test_value_ttl_ok(void)
{
    uint32_t t = 7;

    TEST_ASSERT_NULL(se_setvalue_ttl_check(0, &t));
    TEST_ASSERT_EQUAL_UINT32(0, t);
    TEST_ASSERT_NULL(se_setvalue_ttl_check(1, &t));
    TEST_ASSERT_EQUAL_UINT32(1, t);
    TEST_ASSERT_NULL(se_setvalue_ttl_check(SE_SETVALUE_TTL_DEFAULT, &t));
    TEST_ASSERT_EQUAL_UINT32(300, t);
    TEST_ASSERT_NULL(se_setvalue_ttl_check(86400, &t));
    TEST_ASSERT_EQUAL_UINT32(86400, t);
}

void test_value_ttl_clamp_and_refusal(void)
{
    uint32_t t = 7;

    TEST_ASSERT_NULL(se_setvalue_ttl_check(86401, &t));
    TEST_ASSERT_EQUAL_UINT32(86400, t);
    TEST_ASSERT_NULL(se_setvalue_ttl_check(5000000000LL, &t));
    TEST_ASSERT_EQUAL_UINT32(86400, t);

    t = 7;
    TEST_ASSERT_EQUAL_STRING(
        "setvalue(name, value[, unit[, ttl_s]]): ttl_s must be 0 or more",
        se_setvalue_ttl_check(-1, &t));
    TEST_ASSERT_EQUAL_UINT32(7, t); /* untouched on a refusal */
}
