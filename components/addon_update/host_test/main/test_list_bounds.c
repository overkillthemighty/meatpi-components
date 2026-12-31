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
 * @file test_list_bounds.c
 * @brief The release list's bounds: the 48 KB body, 32 add-ons, 8 releases
 *        for each, the 64 releases kept in all, and a refused document
 *        leaving nothing behind.
 */
#include <stdio.h>
#include <string.h>

#include "test_fixture.h"

#define HEAD "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":["
#define REL_FMT "{\"version\":\"%s\",\"channel\":\"stable\",\"min_fw\":\"6.0.0\"," \
    "\"permissions\":[]," PKG("71680") ",\"yanked\":false}"

static char s_doc[60000];

/** One add-on with @p n releases 1.0.0 ... into s_doc at @p at; the new end. */
static size_t add_addon(size_t at, const char *id, unsigned n, bool comma)
{
    at += (size_t)snprintf(s_doc + at, sizeof(s_doc) - at, "%s{\"id\":\"%s\",\"releases\":[",
                           comma ? "," : "", id);

    for (unsigned i = 0; i < n; i++)
    {
        char ver[16];

        snprintf(ver, sizeof(ver), "1.0.%u", i);
        at += (size_t)snprintf(s_doc + at, sizeof(s_doc) - at, "%s" REL_FMT,
                               (i > 0) ? "," : "", ver);
    }

    return at + (size_t)snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
}

void test_list_too_large(void)
{
    static const char GOOD[] = LIST("wican_pro", ADDON("a", REL("1.0.0", "stable", "6.0.0",
                                                                "false", NO_PERMS, "")));
    char why[64];

    /* a body of exactly 48 KB (padded with white space) is read */
    memset(s_doc, ' ', sizeof(s_doc));
    memcpy(s_doc, GOOD, sizeof(GOOD) - 1);
    TEST_ASSERT_EQUAL(48 * 1024, ADU_LIST_MAX_BYTES);
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, adu_list_parse(s_doc, ADU_LIST_MAX_BYTES, "wican_pro",
                                                   &g_list, why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, g_list.n_rel);

    /* one byte more is refused before it is read */
    TEST_ASSERT_EQUAL(ADU_PARSE_TOO_LARGE,
                      adu_list_parse(s_doc, ADU_LIST_MAX_BYTES + 1, "wican_pro", &g_list,
                                     why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("over 48 KB", why);
    TEST_ASSERT_EQUAL(0, g_list.n_addons);
    TEST_ASSERT_EQUAL_STRING("too_large", adu_parse_code(ADU_PARSE_TOO_LARGE));
}

void test_list_33_addons(void)
{
    size_t at = (size_t)snprintf(s_doc, sizeof(s_doc), "%s", HEAD);

    for (unsigned i = 0; i < 33; i++)
    {
        char id[8];

        snprintf(id, sizeof(id), "a%02u", i);
        at = add_addon(at, id, 1, i > 0);
    }

    snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
    TEST_ASSERT_TRUE(strlen(s_doc) < ADU_LIST_MAX_BYTES);
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(s_doc));
    TEST_ASSERT_EQUAL(32, g_list.n_addons);
    TEST_ASSERT_EQUAL(32, g_list.n_rel);
    TEST_ASSERT_EQUAL(1, g_list.skipped_addons);
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "a31"));
    TEST_ASSERT_NULL(adu_list_find(&g_list, "a32"));

    /* 32 is allowed whole */
    at = (size_t)snprintf(s_doc, sizeof(s_doc), "%s", HEAD);

    for (unsigned i = 0; i < 32; i++)
    {
        char id[8];

        snprintf(id, sizeof(id), "a%02u", i);
        at = add_addon(at, id, 1, i > 0);
    }

    snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(s_doc));
    TEST_ASSERT_EQUAL(32, g_list.n_addons);
    TEST_ASSERT_EQUAL(0, g_list.skipped_addons);
}

void test_list_9_releases(void)
{
    size_t at = (size_t)snprintf(s_doc, sizeof(s_doc), "%s", HEAD);

    at = add_addon(at, "a", 9, false);
    snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(s_doc));
    TEST_ASSERT_EQUAL(1, g_list.n_addons);
    TEST_ASSERT_EQUAL(8, g_list.addon[0].n);
    TEST_ASSERT_EQUAL(8, g_list.n_rel);
    TEST_ASSERT_EQUAL(1, g_list.dropped);

    /* the first 8 of the document are kept, newest first */
    TEST_ASSERT_EQUAL_STRING("1.0.7", adu_list_release(&g_list, &g_list.addon[0], 0)->version);
    TEST_ASSERT_EQUAL_STRING("1.0.0", adu_list_release(&g_list, &g_list.addon[0], 7)->version);
    TEST_ASSERT_NULL(find_rel("a", "1.0.8"));

    /* 8 is allowed whole */
    at = (size_t)snprintf(s_doc, sizeof(s_doc), "%s", HEAD);
    at = add_addon(at, "a", 8, false);
    snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(s_doc));
    TEST_ASSERT_EQUAL(8, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
}

void test_list_pool_bound(void)
{
    /* 9 add-ons with 8 releases are 72: 64 are kept in all, the rest counted */
    size_t at = (size_t)snprintf(s_doc, sizeof(s_doc), "%s", HEAD);

    for (unsigned i = 0; i < 9; i++)
    {
        char id[8];

        snprintf(id, sizeof(id), "a%u", i);
        at = add_addon(at, id, 8, i > 0);
    }

    snprintf(s_doc + at, sizeof(s_doc) - at, "]}");
    TEST_ASSERT_TRUE(strlen(s_doc) < ADU_LIST_MAX_BYTES);
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(s_doc));
    TEST_ASSERT_EQUAL(9, g_list.n_addons);
    TEST_ASSERT_EQUAL(64, g_list.n_rel);
    TEST_ASSERT_EQUAL(8, g_list.dropped);
    TEST_ASSERT_EQUAL(8, g_list.addon[7].n);
    TEST_ASSERT_EQUAL(0, g_list.addon[8].n);        /* listed, with no release kept */
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "a8"));
}

void test_list_failure_leaves_nothing(void)
{
    static const char GOOD[] = LIST("wican_pro", ADDON("a", REL("1.0.0", "stable", "6.0.0",
                                                                "false", NO_PERMS, "")));

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(GOOD));
    TEST_ASSERT_EQUAL(1, g_list.n_addons);

    /* a refused document leaves no half-read view behind */
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_list("{\"schema\":2}"));
    TEST_ASSERT_EQUAL(0, g_list.n_addons);
    TEST_ASSERT_EQUAL(0, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
    TEST_ASSERT_EQUAL_STRING("", g_list.device_type);
    TEST_ASSERT_NULL(adu_list_find(&g_list, "a"));

    /* a refusal late in the document (no addons array) too */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(GOOD));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_list(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":7}"));
    TEST_ASSERT_EQUAL_STRING("", g_list.device_type);
}
