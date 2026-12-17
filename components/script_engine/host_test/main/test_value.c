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
 *        86400, and the refusal of a negative with its exact sentence; the
 *        "autopid." prefix and the age arithmetic of value_age_s().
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

void test_value_autopid_name(void)
{
    TEST_ASSERT_EQUAL_STRING("SOC_D", se_autopid_name("autopid.SOC_D"));
    TEST_ASSERT_EQUAL_STRING("a.b", se_autopid_name("autopid.a.b"));
    TEST_ASSERT_NULL(se_autopid_name("autopid."));
    TEST_ASSERT_NULL(se_autopid_name("autopid"));
    TEST_ASSERT_NULL(se_autopid_name("SOC_D"));
    TEST_ASSERT_NULL(se_autopid_name("battery.voltage"));
    TEST_ASSERT_NULL(se_autopid_name("Autopid.SOC_D"));
    TEST_ASSERT_NULL(se_autopid_name(" autopid.SOC_D"));
    TEST_ASSERT_NULL(se_autopid_name(""));
    TEST_ASSERT_NULL(se_autopid_name(NULL));
}

void test_value_age(void)
{
    double a = -1;

    TEST_ASSERT_TRUE(se_value_age_s(1000000, 1000000, &a));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, a);
    TEST_ASSERT_TRUE(se_value_age_s(1000000, 3500000, &a));
    TEST_ASSERT_EQUAL_DOUBLE(2.5, a);
    TEST_ASSERT_TRUE(se_value_age_s(5000000, 5001999, &a)); /* ms steps */
    TEST_ASSERT_EQUAL_DOUBLE(0.001, a);
    TEST_ASSERT_TRUE(se_value_age_s(1, 121000001, &a));
    TEST_ASSERT_EQUAL_DOUBLE(121.0, a);
    /* a stamp a little ahead of the clock reads as 0, not negative */
    TEST_ASSERT_TRUE(se_value_age_s(2000000, 1999000, &a));
    TEST_ASSERT_EQUAL_DOUBLE(0.0, a);
}

void test_value_age_never_sampled(void)
{
    double a = 42;

    TEST_ASSERT_FALSE(se_value_age_s(0, 5000000, &a));
    TEST_ASSERT_FALSE(se_value_age_s(-1, 5000000, &a));
    TEST_ASSERT_EQUAL_DOUBLE(42, a); /* untouched on a refusal */
}
