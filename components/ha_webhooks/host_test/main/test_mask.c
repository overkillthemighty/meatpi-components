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
 *        console, the exact id check behind DELETE ?id= and its verdict on
 *        a query, and the failed-push words by role and host.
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

/* a password with a '/' in it (not allowed, not refused): no part shows */
static void test_mask_hides_an_unclear_password(void)
{
    char m[HW_MASKED_LEN];

    hw_url_host("https://u:p/ss@ha.example.com/api/webhook/" ID, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("(hidden)", m);
    hw_url_masked("https://u:p/ss@ha.example.com/api/webhook/" ID, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("https://(hidden)", m);
    TEST_ASSERT_NULL(strstr(m, "ss"));
    TEST_ASSERT_FALSE(hw_url_names_id("https://u:p/ss@h/api/webhook/" ID, ID));
    /* the same with a '?' or a '#' in the password (second review) */
    hw_url_host("https://user:pa?ss@ha.example.com/api/webhook/" ID, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("(hidden)", m);
    hw_url_masked("https://user:pa#ss@ha.example.com/api/webhook/" ID, m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("https://(hidden)", m);
}

/* the longest address the settings take: the masked one fits whole, the
   "…" never cut in the middle of its bytes */
static void test_mask_fits_the_longest_address(void)
{
    char url[HW_URL_LEN];
    char m[HW_MASKED_LEN];

    memset(url, 'h', sizeof(url) - 1);
    memcpy(url, "http://", 7);
    url[sizeof(url) - 3] = '/';
    url[sizeof(url) - 2] = 'x';
    url[sizeof(url) - 1] = '\0';
    hw_url_masked(url, m, sizeof(m));
    TEST_ASSERT_EQUAL_size_t(strlen(url) + 2, strlen(m));
    TEST_ASSERT_EQUAL_STRING("/\xE2\x80\xA6", m + strlen(m) - 4);
}

static void test_mask_delete_verdict(void)
{
    const char *u = "http://homeassistant.local:8123/api/webhook/" ID;
    const char *f = "https://ha.example.com/api/webhook/" ID "2";

    TEST_ASSERT_EQUAL(0, hw_delete_verdict(NULL, u, ""));     /* plain clear */
    TEST_ASSERT_EQUAL(0, hw_delete_verdict("", u, ""));
    TEST_ASSERT_EQUAL(1, hw_delete_verdict("id=" ID, u, ""));
    TEST_ASSERT_EQUAL(1, hw_delete_verdict("x=1&id=" ID, u, ""));
    TEST_ASSERT_EQUAL(1, hw_delete_verdict("id=" ID "2", u, f)); /* failover */
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id=WRONG", u, f));
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("x&id=WRONG", u, f)); /* review */
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id", u, f));
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id=", u, f));
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("x=1", u, f));     /* no id */
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id=" ID "&id=" ID, u, f));
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id=" ID, "", ""));
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict("id&id=" ID, u, f)); /* bare id */
    TEST_ASSERT_EQUAL(1, hw_delete_verdict("&&id=" ID "&", u, f)); /* empty pairs */

    char longq[HW_URL_LEN + 8];                         /* an id too long */

    memset(longq, 'a', sizeof(longq) - 1);
    memcpy(longq, "id=", 3);
    longq[sizeof(longq) - 1] = '\0';
    TEST_ASSERT_EQUAL(-1, hw_delete_verdict(longq, u, f));
}

static void test_mask_fail_words(void)
{
    hw_fail_t f[2] = { 0 };
    char out[HW_URLS * (HW_HOST_LEN + HW_REASON_LEN + HW_FAIL_CODE_LEN + 16)];

    f[0].slot = 1;
    strcpy(f[0].host, "homeassistant.local:8123");
    strcpy(f[0].reason, "no_answer");
    strcpy(f[0].code, "esp-tls 0x8006");
    f[1].slot = 2;
    strcpy(f[1].reason, "dns");
    strcpy(f[1].code, "dns");
    hw_fail_words(f, 2, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("main homeassistant.local:8123 no_answer "
                             "[esp-tls 0x8006], failover (none) dns [dns]", out);
    hw_fail_words(f, 0, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("", out);
}

void run_mask_tests(void)
{
    RUN_TEST(test_mask_host);
    RUN_TEST(test_mask_hides_the_id);
    RUN_TEST(test_mask_names_id_exactly);
    RUN_TEST(test_mask_hides_an_unclear_password);
    RUN_TEST(test_mask_fits_the_longest_address);
    RUN_TEST(test_mask_delete_verdict);
    RUN_TEST(test_mask_fail_words);
}
