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
 * @file test_perm_api.c
 * @brief The public permissions API (2026-12-30): addon_manager_perms_parse()
 *        with the manifest's names, bounds and sentences, and
 *        addon_manager_perms_added() with its implications.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"

#define LIST(...) ((const char *const[]){ __VA_ARGS__ })
#define COUNT(...) (sizeof(LIST(__VA_ARGS__)) / sizeof(char *))

static addon_perms_t perms(const char *const *names, size_t n)
{
    addon_perms_t p;
    char why[96];

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(names, n, &p, why,
                                                        sizeof(why)));
    return p;
}

#define P(...) perms(LIST(__VA_ARGS__), COUNT(__VA_ARGS__))

static size_t added(const addon_perms_t *o, const addon_perms_t *n, char *out,
                    size_t cap)
{
    return addon_manager_perms_added(o, n, out, cap);
}

/* ---- parse ------------------------------------------------------------- */

void test_perm_api_parse_every_name(void)
{
    addon_perms_t p = P("serial", "serial:1a2b:00ff", "values.read",
                        "events.read", "store", "secrets", "logger", "sd",
                        "ble.state", "ble.scan", "ble.connect", "publish", "usb.info");

    TEST_ASSERT_TRUE(p.serial_any);
    TEST_ASSERT_EQUAL_UINT8(1, p.n_serial);
    TEST_ASSERT_EQUAL_HEX16(0x1a2b, p.vid[0]);
    TEST_ASSERT_EQUAL_HEX16(0x00ff, p.pid[0]);
    TEST_ASSERT_EQUAL_HEX16(0xfff, p.bits);

    addon_perms_t none = P("store");

    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_STORE, none.bits);
    TEST_ASSERT_FALSE(none.serial_any);

    addon_perms_t empty;
    char why[16] = "x";

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(NULL, 0, &empty, why,
                                                        sizeof(why)));
    TEST_ASSERT_EQUAL_UINT16(0, empty.bits);
    TEST_ASSERT_EQUAL_STRING("", why);
}

static void refused(const char *const *names, size_t n, const char *sentence)
{
    addon_perms_t p;
    char why[96];

    memset(&p, 0xaa, sizeof(p));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(names, n, &p, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING(sentence, why);
    TEST_ASSERT_EQUAL_UINT16(0, p.bits);          /* nothing half granted */
    TEST_ASSERT_FALSE(p.serial_any);
    TEST_ASSERT_EQUAL_UINT8(0, p.n_serial);
}

void test_perm_api_parse_refusals(void)
{
    refused(LIST("store", "bogus"), 2, "permission \"bogus\" is not known");
    refused(LIST("Store"), 1, "permission \"Store\" is not known");
    refused(LIST("serial:12"), 1, "permission \"serial:12\" is not known");
    refused(LIST("serial:12345:1"), 1,
            "permission \"serial:12345:1\" is not known");
    refused(LIST("store", ""), 2, "permissions must be a list of names");
    refused(LIST("store", NULL), 2, "permissions must be a list of names");
    refused(LIST("abcdefghijklmnopqrstuvwxyz0123456"), 1,
            "permissions: a name is not known");
    refused(LIST("serial:1:1", "serial:2:2", "serial:3:3", "serial:4:4",
                 "serial:5:5"), 5, "permissions: 4 serial:VID:PID names at most");
}

void test_perm_api_parse_bounds(void)
{
    static const char *names[256];
    addon_perms_t p;
    char why[64];

    /* 31 characters is a name that fits (and is not known); 32 does not fit */
    refused(LIST("abcdefghijklmnopqrstuvwxyz01234"), 1,
            "permission \"abcdefghijklmnopqrstuvwxyz01234\" is not known");

    for (size_t i = 0; i < 256; i++)
    {
        names[i] = "store";
    }

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(names, 255, &p, why,
                                                        sizeof(why)));
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_STORE, p.bits);
    refused(names, 256, "permissions has too many names");

    /* four serial ids and a repeat are fine */
    p = P("serial:1:1", "serial:2:2", "serial:3:3", "serial:4:4", "serial:4:4");
    TEST_ASSERT_EQUAL_UINT8(4, p.n_serial);

    /* a NULL or a short why is fine */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(LIST("x"), 1, &p, NULL, 0));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(LIST("x"), 1, &p, why, 8));
    TEST_ASSERT_EQUAL_STRING("permiss", why);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(NULL, 1, &p, why, sizeof(why)));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(NULL, 0, NULL, why, sizeof(why)));
}

/* the manifest parser says the same, in the same words */
void test_perm_api_parse_matches_the_manifest(void)
{
    static const char *const BAD[] =
    {
        "\"bogus\"", "\"\"", "\"serial:1:1\",\"serial:2:2\",\"serial:3:3\","
        "\"serial:4:4\",\"serial:5:5\"", "\"abcdefghijklmnopqrstuvwxyz0123456\"",
    };
    static const char *const NAMES[][5] =
    {
        { "bogus" }, { "" }, { "serial:1:1", "serial:2:2", "serial:3:3",
                               "serial:4:4", "serial:5:5" },
        { "abcdefghijklmnopqrstuvwxyz0123456" },
    };
    static const size_t N[] = { 1, 1, 5, 1 };

    for (size_t i = 0; i < 4; i++)
    {
        char json[400];
        char mwhy[96];
        char why[96];
        addon_manifest_t m;
        addon_perms_t p;

        snprintf(json, sizeof(json),
                 "{\"id\":\"x\",\"version\":\"1\",\"permissions\":[%s]}", BAD[i]);
        TEST_ASSERT_NOT_EQUAL(ESP_OK, addon_manifest_parse(json, strlen(json), &m,
                                                           mwhy, sizeof(mwhy)));
        TEST_ASSERT_NOT_EQUAL(ESP_OK, addon_manager_perms_parse(NAMES[i], N[i], &p,
                                                                why, sizeof(why)));
        TEST_ASSERT_EQUAL_STRING(mwhy, why);
    }

    const char *good = "{\"id\":\"x\",\"version\":\"1\",\"permissions\":"
                       "[\"serial:1:1\",\"ble.scan\",\"publish\"]}";
    addon_manifest_t m;
    char mwhy[96];

    TEST_ASSERT_EQUAL(ESP_OK, addon_manifest_parse(good, strlen(good), &m, mwhy,
                                                   sizeof(mwhy)));

    addon_perms_t p = P("serial:1:1", "ble.scan", "publish");

    TEST_ASSERT_TRUE(addon_perms_same(&m.perms, &p));
}

/* ---- added ------------------------------------------------------------- */

void test_perm_api_added_basic(void)
{
    char out[96];
    addon_perms_t o = P("serial", "store");
    addon_perms_t n = P("serial", "store", "values.read", "publish");

    TEST_ASSERT_EQUAL_UINT(2, added(&o, &n, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("values.read,publish", out);
    TEST_ASSERT_EQUAL_UINT(0, added(&n, &o, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_EQUAL_UINT(0, added(&o, &o, out, sizeof(out)));

    /* from nothing: every permission, the manifest's order, serial first */
    addon_perms_t none;

    memset(&none, 0, sizeof(none));
    n = P("publish", "store", "serial:0001:00ab", "serial", "ble.scan");
    TEST_ASSERT_EQUAL_UINT(4, added(&none, &n, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("serial,store,ble.scan,publish", out);

    /* NULL old is nothing granted */
    TEST_ASSERT_EQUAL_UINT(4, added(NULL, &n, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(0, added(&o, NULL, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("", out);
    TEST_ASSERT_EQUAL_UINT(2, added(&o, &(addon_perms_t){ .bits = 6 }, NULL, 0));
}

void test_perm_api_added_ble_implications(void)
{
    char out[96];
    addon_perms_t state = P("ble.state");
    addon_perms_t scan = P("ble.scan");
    addon_perms_t conn = P("ble.connect");
    addon_perms_t both = P("ble.state", "ble.scan");

    TEST_ASSERT_EQUAL_UINT(0, added(&scan, &state, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(0, added(&conn, &state, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(1, added(&state, &scan, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", out);
    TEST_ASSERT_EQUAL_UINT(1, added(&state, &conn, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect", out);
    /* connect does not include scan, nor scan connect */
    TEST_ASSERT_EQUAL_UINT(1, added(&conn, &scan, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", out);
    TEST_ASSERT_EQUAL_UINT(1, added(&scan, &conn, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect", out);
    /* the new ble.state next to ble.scan is not named twice */
    TEST_ASSERT_EQUAL_UINT(1, added(NULL, &both, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", out);
    TEST_ASSERT_EQUAL_UINT(0, added(&both, &scan, out, sizeof(out)));
    /* ble.state alone from nothing is named */
    TEST_ASSERT_EQUAL_UINT(1, added(NULL, &state, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.state", out);
}

void test_perm_api_added_serial(void)
{
    char out[96];
    addon_perms_t any = P("serial");
    addon_perms_t one = P("serial:1234:5678");
    addon_perms_t two = P("serial:1234:5678", "serial:0001:0002");

    TEST_ASSERT_EQUAL_UINT(0, added(&any, &one, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(0, added(&any, &two, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(1, added(&one, &any, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("serial", out);
    TEST_ASSERT_EQUAL_UINT(1, added(&one, &two, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("serial:0001:0002", out);
    TEST_ASSERT_EQUAL_UINT(0, added(&two, &one, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(2, added(NULL, &two, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("serial:1234:5678,serial:0001:0002", out);

    /* a plain `serial` in the new version covers its own ids */
    addon_perms_t both = P("serial", "serial:0001:0002");

    TEST_ASSERT_EQUAL_UINT(1, added(NULL, &both, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("serial", out);
}

void test_perm_api_added_output_bounds(void)
{
    char out[96];
    addon_perms_t n = P("values.read", "store", "publish");
    addon_perms_t none;

    memset(&none, 0, sizeof(none));

    /* the count is whole; the text is cut at a name */
    char small[16];

    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, small, sizeof(small)));
    TEST_ASSERT_EQUAL_STRING("values.read", small);
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, small, 12));
    TEST_ASSERT_EQUAL_STRING("values.read", small);
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, small, 11));
    TEST_ASSERT_EQUAL_STRING("", small);
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, small, 1));
    TEST_ASSERT_EQUAL_STRING("", small);
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, NULL, 0));
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, out, 0));
    TEST_ASSERT_EQUAL_UINT(3, added(&none, &n, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("values.read,store,publish", out);
}

void test_perm_api_same(void)
{
    addon_perms_t a = P("ble.scan", "store");
    addon_perms_t b = P("store", "ble.state", "ble.scan");
    addon_perms_t c = P("store", "ble.scan", "sd");

    TEST_ASSERT_TRUE(addon_perms_same(&a, &b));
    TEST_ASSERT_TRUE(addon_perms_same(&b, &a));
    TEST_ASSERT_FALSE(addon_perms_same(&a, &c));
    TEST_ASSERT_FALSE(addon_perms_same(&c, &a));
    TEST_ASSERT_TRUE(addon_perms_same(&c, &c));
}
