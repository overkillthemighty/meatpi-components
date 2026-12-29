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
 * @file test_publish.c
 * @brief The `publish` permission's pure parts (2026-12-29): the permission
 *        name, the ttl_s and unit rules, the refusal sentences, the list of
 *        published names and its clearing, and the call rate.
 */
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_publish.h"

static char s_cleared[ADDON_PUB_NAMES_MAX + 4][ADDON_PUB_NAME_LEN];
static int  s_n_cleared;

static esp_err_t fake_clear(const char *name)
{
    snprintf(s_cleared[s_n_cleared++], ADDON_PUB_NAME_LEN, "%s", name);
    return ESP_OK;
}

void test_publish_permission_name(void)
{
    addon_perms_t p;
    char name[24];
    addon_manifest_t m;
    char err[96];
    const char *json = "{\"id\":\"a\",\"version\":\"1\","
                       "\"permissions\":[\"publish\"]}";

    memset(&p, 0, sizeof(p));
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "publish"));
    TEST_ASSERT_EQUAL(ADDON_PERM_PUBLISH, p.bits);
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "logger"));
    TEST_ASSERT_TRUE(addon_perm_name(&p, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("logger", name);
    TEST_ASSERT_TRUE(addon_perm_name(&p, 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("publish", name);
    TEST_ASSERT_FALSE(addon_perm_name(&p, 2, name, sizeof(name)));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "Publish"));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "publish.value"));
    TEST_ASSERT_NOT_EQUAL(ADDON_PERM_PUBLISH, ADDON_PERM_SD);
    TEST_ASSERT_NOT_EQUAL(ADDON_PERM_PUBLISH, ADDON_PERM_LOGGER);

    memset(&m, 0, sizeof(m));
    TEST_ASSERT_EQUAL(ESP_OK, addon_manifest_parse(json, strlen(json), &m, err,
                                                   sizeof(err)));
    TEST_ASSERT_EQUAL(ADDON_PERM_PUBLISH, m.perms.bits);
}

void test_publish_ttl(void)
{
    uint32_t t = 0;

    TEST_ASSERT_TRUE(addon_pub_ttl(1, &t));
    TEST_ASSERT_EQUAL_UINT32(1, t);
    TEST_ASSERT_TRUE(addon_pub_ttl(86400, &t));
    TEST_ASSERT_EQUAL_UINT32(86400, t);
    TEST_ASSERT_TRUE(addon_pub_ttl(60.0, &t));
    TEST_ASSERT_EQUAL_UINT32(60, t);

    t = 7;
    TEST_ASSERT_FALSE(addon_pub_ttl(0, &t));            /* never expires */
    TEST_ASSERT_FALSE(addon_pub_ttl(-1, &t));
    TEST_ASSERT_FALSE(addon_pub_ttl(86401, &t));
    TEST_ASSERT_FALSE(addon_pub_ttl(1.5, &t));
    TEST_ASSERT_FALSE(addon_pub_ttl(0.5, &t));
    TEST_ASSERT_FALSE(addon_pub_ttl(NAN, &t));
    TEST_ASSERT_FALSE(addon_pub_ttl(INFINITY, &t));
    TEST_ASSERT_EQUAL_UINT32(7, t);                     /* untouched */
    TEST_ASSERT_EQUAL(300, ADDON_PUB_TTL_DEFAULT);
    TEST_ASSERT_EQUAL_STRING(
        "ttl_s must be 1 to 86400 (seconds until the value is gone)",
        ADDON_PUB_TTL_SENTENCE);
    TEST_ASSERT_EQUAL_STRING("publish(name, value[, unit[, ttl_s]])",
                             ADDON_PUB_USAGE);
}

void test_publish_unit(void)
{
    TEST_ASSERT_TRUE(addon_pub_unit_ok(NULL));
    TEST_ASSERT_TRUE(addon_pub_unit_ok(""));
    TEST_ASSERT_TRUE(addon_pub_unit_ok("C"));
    TEST_ASSERT_TRUE(addon_pub_unit_ok("1234567"));
    TEST_ASSERT_FALSE(addon_pub_unit_ok("12345678"));
}

void test_publish_refusal_sentences(void)
{
    char line[160];

    addon_pub_refusal(ESP_ERR_INVALID_ARG, "bad name", line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("publish bad name: the name must be 1 to 31 of "
                             "A-Z, a-z, 0-9 and _ (or the value is not a "
                             "number)", line);
    addon_pub_refusal(ESP_ERR_INVALID_STATE, "gps_lat", line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("publish gps_lat: that name is an AutoPID "
                             "parameter or a value of the firmware", line);
    addon_pub_refusal(ESP_ERR_NO_MEM, "t13", line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("publish t13: the table of published values is "
                             "full (12 for scripts and add-ons together)",
                             line);
    addon_pub_refusal(ESP_FAIL, "x", line, sizeof(line));
    TEST_ASSERT_EQUAL_STRING("publish x: the value was not taken", line);

    /* a long name is cut at 31 characters, the line fits addon_warn's 128 */
    addon_pub_refusal(ESP_ERR_NO_MEM, "0123456789012345678901234567890123456789",
                      line, sizeof(line));
    TEST_ASSERT_NOT_NULL(strstr(line, "publish 0123456789012345678901234567890:"));
    addon_pub_refusal(ESP_ERR_INVALID_ARG, "0123456789012345678901234567890123",
                      line, sizeof(line));
    TEST_ASSERT_TRUE(strlen(line) < 128);
}

void test_publish_name_list(void)
{
    addon_pub_t p;
    char n[16];

    memset(&p, 0, sizeof(p));
    addon_pub_note(&p, "a");
    addon_pub_note(&p, "b");
    addon_pub_note(&p, "a");                        /* kept once */
    TEST_ASSERT_EQUAL(2, p.n);
    TEST_ASSERT_TRUE(addon_pub_has(&p, "a"));
    TEST_ASSERT_FALSE(addon_pub_has(&p, "c"));
    TEST_ASSERT_TRUE(addon_pub_forget(&p, "a"));
    TEST_ASSERT_FALSE(addon_pub_forget(&p, "a"));
    TEST_ASSERT_EQUAL(1, p.n);
    TEST_ASSERT_EQUAL_STRING("b", p.name[0]);

    /* a 13th distinct name drops the oldest */
    memset(&p, 0, sizeof(p));

    for (int i = 0; i < ADDON_PUB_NAMES_MAX + 1; i++)
    {
        snprintf(n, sizeof(n), "n%d", i);
        addon_pub_note(&p, n);
    }

    TEST_ASSERT_EQUAL(ADDON_PUB_NAMES_MAX, p.n);
    TEST_ASSERT_FALSE(addon_pub_has(&p, "n0"));
    TEST_ASSERT_TRUE(addon_pub_has(&p, "n1"));
    TEST_ASSERT_TRUE(addon_pub_has(&p, "n12"));

    /* a name of 32 characters is never on the list */
    addon_pub_note(&p, "01234567890123456789012345678901");
    TEST_ASSERT_FALSE(addon_pub_has(&p, "01234567890123456789012345678901"));
}

void test_publish_clear_all_on_stop(void)
{
    addon_pub_t p;

    memset(&p, 0, sizeof(p));
    s_n_cleared = 0;
    TEST_ASSERT_EQUAL(0, addon_pub_clear_all(&p, fake_clear));

    addon_pub_note(&p, "freezer_a");
    addon_pub_note(&p, "freezer_b");
    addon_pub_note(&p, "gone");
    TEST_ASSERT_TRUE(addon_pub_forget(&p, "gone"));     /* unpublished */
    TEST_ASSERT_EQUAL(2, addon_pub_clear_all(&p, fake_clear));
    TEST_ASSERT_EQUAL(2, s_n_cleared);
    TEST_ASSERT_EQUAL_STRING("freezer_a", s_cleared[0]);
    TEST_ASSERT_EQUAL_STRING("freezer_b", s_cleared[1]);
    TEST_ASSERT_EQUAL(0, p.n);
    TEST_ASSERT_EQUAL(0, addon_pub_clear_all(&p, fake_clear));
}

void test_publish_rate(void)
{
    addon_pub_t p;
    int sent = 0;

    memset(&p, 0, sizeof(p));

    for (int i = 0; i < 30; i++)
    {
        sent += addon_rate_take(&p.rate, 1000) ? 1 : 0;
    }

    TEST_ASSERT_EQUAL(20, sent);                        /* the burst */
    TEST_ASSERT_FALSE(addon_rate_take(&p.rate, 1099));
    TEST_ASSERT_TRUE(addon_rate_take(&p.rate, 1100));   /* 10 a second */
}
