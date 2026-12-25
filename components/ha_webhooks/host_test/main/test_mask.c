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
 * @file test_mask.c
 * @brief The webhook address without its secret (2026-12-25, pure): the
 *        host for the log lines, the masked address for the API and the
 *        console, and the exact id check behind DELETE ?id=.
 */
#include <string.h>

#include "unity.h"

#include "ha_webhooks_private.h"

#define ID "0123456789abcdef0123456789abcdefWXYZ"

static void test_mask_host(void)
{
    char h[HW_HOST_LEN];

    hw_url_host("http://homeassistant.local:8123/api/webhook/" ID, h, sizeof(h));
    TEST_ASSERT_EQUAL_STRING("homeassistant.local:8123", h);
    hw_url_host("https://ha.example.com/api/webhook/" ID, h, sizeof(h));
    TEST_ASSERT_EQUAL_STRING("ha.example.com", h);
    hw_url_host("https://user:pw@ha.example.com?x=1", h, sizeof(h));
    TEST_ASSERT_EQUAL_STRING("ha.example.com", h);
    hw_url_host("", h, sizeof(h));
    TEST_ASSERT_EQUAL_STRING("", h);
    hw_url_host("http://a-very-long-host-name-that-goes-on.example.com:8123/x", h, 12);
    TEST_ASSERT_EQUAL_STRING("a-very-long", h);
}

static void test_mask_hides_the_id(void)
{
    char m[HW_URL_LEN];

    hw_url_masked("http://homeassistant.local:8123/api/webhook/" ID, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("http://homeassistant.local:8123/\xE2\x80\xA6WXYZ", m);
    TEST_ASSERT_NULL(strstr(m, "0123456789"));
    /* a short last part shows nothing of it; a trailing slash is skipped */
    hw_url_masked("https://ha.example.com/api/webhook/short/", m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("https://ha.example.com/\xE2\x80\xA6", m);
    hw_url_masked("https://ha.example.com", m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("https://ha.example.com", m);
    /* credentials in the address never come out */
    hw_url_masked("https://user:pw@ha.example.com/p", m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("https://ha.example.com/\xE2\x80\xA6", m);
    hw_url_masked("", m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("", m);
}

static void test_mask_names_id_exactly(void)
{
    const char *u = "http://homeassistant.local:8123/api/webhook/" ID;

    TEST_ASSERT_TRUE(hw_url_names_id(u, ID));
    TEST_ASSERT_TRUE(hw_url_names_id("https://h/api/webhook/" ID "?a=1", ID));
    TEST_ASSERT_FALSE(hw_url_names_id(u, "WXYZ"));          /* a tail only */
    TEST_ASSERT_FALSE(hw_url_names_id(u, ID "0"));
    TEST_ASSERT_FALSE(hw_url_names_id(u, ""));
    TEST_ASSERT_FALSE(hw_url_names_id(u, "webhook/" ID));   /* no slashes */
    TEST_ASSERT_FALSE(hw_url_names_id("https://h/other/" ID, ID));
    TEST_ASSERT_FALSE(hw_url_names_id("", ID));
    TEST_ASSERT_FALSE(hw_url_names_id(NULL, ID));
}

void run_mask_tests(void)
{
    RUN_TEST(test_mask_host);
    RUN_TEST(test_mask_hides_the_id);
    RUN_TEST(test_mask_names_id_exactly);
}
