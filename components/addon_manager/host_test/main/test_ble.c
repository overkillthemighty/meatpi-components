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
 * @file test_ble.c
 * @brief The Bluetooth parts of an add-on (2026-12-28): the advertising
 *        payload parser (good, truncated, zero length, oversize, every
 *        type), the UUID text, the filter, the permissions `ble.state` and
 *        `ble.scan` in the manifest, and the add-on's part of
 *        GET /api/addons.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble.h"

static addon_ad_t ad;

static void parse(const uint8_t *d, size_t n)
{
    addon_ad_parse(d, n, &ad);
}

/* ---- the parser ------------------------------------------------------------- */

void test_ble_parse_every_type(void)
{
    static const uint8_t P[] =
    {
        2, 0x01, 0x06,                              /* flags               */
        3, 0x03, 0x0F, 0x18,                        /* 16 bit UUID: 180F   */
        5, 0x05, 0x78, 0x56, 0x34, 0x12,            /* 32 bit UUID         */
        4, 0x09, 'a', 'b', 'c',                     /* complete name       */
        5, 0x16, 0x0F, 0x18, 0x55, 0x66,            /* service data 16     */
        6, 0xFF, 0x4C, 0x00, 0x01, 0x02, 0x03,      /* manufacturer data   */
    };

    parse(P, sizeof(P));
    TEST_ASSERT_TRUE(ad.has_flags);
    TEST_ASSERT_EQUAL_HEX8(0x06, ad.flags);
    TEST_ASSERT_EQUAL(2, ad.n_uuids);
    TEST_ASSERT_TRUE(ad.has_name);
    TEST_ASSERT_TRUE(ad.name_complete);
    TEST_ASSERT_EQUAL(3, ad.name_len);
    TEST_ASSERT_EQUAL_MEMORY("abc", P + ad.name_off, 3);
    TEST_ASSERT_EQUAL(1, ad.n_svc);
    TEST_ASSERT_EQUAL(2, ad.svc[0].len);
    TEST_ASSERT_EQUAL_HEX8(0x55, P[ad.svc[0].off]);
    TEST_ASSERT_TRUE(ad.has_mfg);
    TEST_ASSERT_EQUAL(5, ad.mfg_len);
    TEST_ASSERT_EQUAL_HEX8(0x4C, P[ad.mfg_off]);

    char t[ADDON_UUID_TEXT_MAX];

    addon_uuid_format(&ad.uuid[0], t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("180F", t);
    addon_uuid_format(&ad.uuid[1], t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("12345678", t);
    addon_uuid_format(&ad.svc[0].uuid, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("180F", t);
}

void test_ble_parse_128_and_lists(void)
{
    uint8_t p[31];
    size_t n = 0;

    /* a 128 bit list of one, then service data 32 and 128, two names */
    p[n++] = 17; p[n++] = 0x07;
    for (int i = 0; i < 16; i++)
    {
        p[n++] = (uint8_t)(0x10 + i);
    }

    parse(p, n);
    TEST_ASSERT_EQUAL(1, ad.n_uuids);

    char t[ADDON_UUID_TEXT_MAX];

    addon_uuid_format(&ad.uuid[0], t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("1f1e1d1c-1b1a-1918-1716-151413121110", t);

    /* a 16 bit list of three, one more byte at its end: three UUIDs */
    static const uint8_t L[] = { 8, 0x02, 1, 0, 2, 0, 3, 0, 9 };

    parse(L, sizeof(L));
    TEST_ASSERT_EQUAL(3, ad.n_uuids);

    /* a short name, then a complete one: the complete one wins; the
       other way round it is kept */
    static const uint8_t N1[] = { 3, 0x08, 'x', 'y', 4, 0x09, 'a', 'b', 'c' };
    static const uint8_t N2[] = { 4, 0x09, 'a', 'b', 'c', 3, 0x08, 'x', 'y' };

    parse(N1, sizeof(N1));
    TEST_ASSERT_TRUE(ad.name_complete);
    TEST_ASSERT_EQUAL(3, ad.name_len);
    parse(N2, sizeof(N2));
    TEST_ASSERT_TRUE(ad.name_complete);
    TEST_ASSERT_EQUAL(3, ad.name_len);

    static const uint8_t S[] = { 4, 0x08, 'x', 'y', 'z' };

    parse(S, sizeof(S));
    TEST_ASSERT_TRUE(ad.has_name);
    TEST_ASSERT_FALSE(ad.name_complete);

    /* service data of 32 bits, with no bytes after the UUID */
    static const uint8_t D[] = { 5, 0x20, 1, 2, 3, 4 };

    parse(D, sizeof(D));
    TEST_ASSERT_EQUAL(1, ad.n_svc);
    TEST_ASSERT_EQUAL(0, ad.svc[0].len);
}

void test_ble_parse_malformed(void)
{
    /* empty, NULL */
    parse(NULL, 0);
    TEST_ASSERT_FALSE(ad.has_name);
    parse((const uint8_t *)"", 0);
    TEST_ASSERT_EQUAL(0, ad.n_uuids);

    /* truncated: the length runs past the end; what came before is kept */
    static const uint8_t T[] = { 2, 0x01, 0x06, 9, 0x09, 'a', 'b' };

    parse(T, sizeof(T));
    TEST_ASSERT_TRUE(ad.has_flags);
    TEST_ASSERT_FALSE(ad.has_name);

    /* a zero length ends the data: padding after it is not read */
    static const uint8_t Z[] = { 2, 0x01, 0x06, 0, 3, 0x09, 'a', 'b' };

    parse(Z, sizeof(Z));
    TEST_ASSERT_TRUE(ad.has_flags);
    TEST_ASSERT_FALSE(ad.has_name);

    /* a length of 1: a type and no data */
    static const uint8_t E[] = { 1, 0x09, 1, 0x01, 1, 0xFF, 1, 0x03 };

    parse(E, sizeof(E));
    TEST_ASSERT_FALSE(ad.has_name);
    TEST_ASSERT_FALSE(ad.has_flags);
    TEST_ASSERT_FALSE(ad.has_mfg);
    TEST_ASSERT_EQUAL(0, ad.n_uuids);

    /* manufacturer data under 2 bytes (no company id) is skipped; service
       data shorter than its UUID too */
    static const uint8_t M[] = { 2, 0xFF, 0x4C, 3, 0x16, 0x0F, 0x18 + 0 };
    static const uint8_t S[] = { 2, 0x16, 0x0F };

    parse(M, sizeof(M));
    TEST_ASSERT_FALSE(ad.has_mfg);
    TEST_ASSERT_EQUAL(1, ad.n_svc);
    parse(S, sizeof(S));
    TEST_ASSERT_EQUAL(0, ad.n_svc);

    /* a 128 bit list that is 15 bytes long holds no UUID */
    uint8_t p[17];

    memset(p, 7, sizeof(p));
    p[0] = 16;
    p[1] = 0x07;
    parse(p, 17);
    TEST_ASSERT_EQUAL(0, ad.n_uuids);

    /* unknown types are skipped and the next is read */
    static const uint8_t U[] = { 3, 0x2A, 1, 2, 2, 0x01, 0x04 };

    parse(U, sizeof(U));
    TEST_ASSERT_TRUE(ad.has_flags);
    TEST_ASSERT_EQUAL_HEX8(0x04, ad.flags);
}

void test_ble_parse_oversize_and_limits(void)
{
    /* more than 31 bytes: only the first 31 are looked at, the structure
       that crosses 31 is dropped */
    uint8_t p[64];

    memset(p, 0, sizeof(p));
    p[0] = 2; p[1] = 0x01; p[2] = 0x06;
    p[3] = 30; p[4] = 0x09;                     /* ends at byte 34 */
    memset(p + 5, 'a', 29);
    parse(p, sizeof(p));
    TEST_ASSERT_TRUE(ad.has_flags);
    TEST_ASSERT_FALSE(ad.has_name);

    /* the same name, whole inside 31 */
    p[3] = 27;
    parse(p, 31);
    TEST_ASSERT_TRUE(ad.has_name);
    TEST_ASSERT_EQUAL(26, ad.name_len);

    /* 14 16-bit UUIDs fit in 31: 8 are kept; 5 service data: 4 kept */
    uint8_t q[31];
    size_t n = 0;

    q[n++] = 29; q[n++] = 0x03;
    for (int i = 0; i < 14; i++)
    {
        q[n++] = (uint8_t)i;
        q[n++] = 0;
    }

    parse(q, n);
    TEST_ASSERT_EQUAL(ADDON_AD_UUIDS_MAX, ad.n_uuids);

    n = 0;
    for (int i = 0; i < 5; i++)
    {
        q[n++] = 4; q[n++] = 0x16; q[n++] = (uint8_t)i; q[n++] = 0; q[n++] = 9;
    }

    parse(q, n);
    TEST_ASSERT_EQUAL(ADDON_AD_SVC_MAX, ad.n_svc);

    /* only the first manufacturer data is kept */
    static const uint8_t M[] = { 3, 0xFF, 1, 0, 3, 0xFF, 2, 0 };

    parse(M, sizeof(M));
    TEST_ASSERT_EQUAL_HEX8(1, M[ad.mfg_off]);
}

/* ---- UUID text --------------------------------------------------------------- */

void test_ble_uuid_text(void)
{
    addon_uuid_t u;
    addon_uuid_t v;
    char t[ADDON_UUID_TEXT_MAX];

    TEST_ASSERT_TRUE(addon_uuid_parse("180f", &u));
    addon_uuid_format(&u, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("180F", t);

    /* a 32 bit one, and its 16 bit form is the same UUID as the long one */
    TEST_ASSERT_TRUE(addon_uuid_parse("0000180F", &v));
    TEST_ASSERT_EQUAL_MEMORY(u.b, v.b, 16);
    TEST_ASSERT_TRUE(addon_uuid_parse("0000180f-0000-1000-8000-00805f9b34fb", &v));
    TEST_ASSERT_EQUAL_MEMORY(u.b, v.b, 16);
    TEST_ASSERT_TRUE(addon_uuid_parse("0000180F00001000800000805F9B34FB", &v));
    TEST_ASSERT_EQUAL_MEMORY(u.b, v.b, 16);
    TEST_ASSERT_TRUE(addon_uuid_parse("12345678", &v));
    addon_uuid_format(&v, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("12345678", t);

    /* a 128 bit one off the base keeps its text, in lower case */
    TEST_ASSERT_TRUE(addon_uuid_parse("6E400001-B5A3-F393-E0A9-E50E24DCCA9E", &u));
    addon_uuid_format(&u, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("6e400001-b5a3-f393-e0a9-e50e24dcca9e", t);
    TEST_ASSERT_EQUAL_HEX8(0x9E, u.b[0]);   /* on the air: last byte first */
    TEST_ASSERT_EQUAL_HEX8(0x6E, u.b[15]);

    /* refused: sizes, characters, dashes in the wrong places */
    TEST_ASSERT_FALSE(addon_uuid_parse(NULL, &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("", &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("180", &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("18G0", &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("180F0", &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("6E400001+B5A3-F393-E0A9-E50E24DCCA9E", &u));
    TEST_ASSERT_FALSE(addon_uuid_parse("6E400001-B5A3-F393-E0A9-E50E24DCCA9", &u));
    TEST_ASSERT_FALSE(addon_uuid_expand((const uint8_t *)t, 3, &u));
}

/* ---- the filter ---------------------------------------------------------------- */

static const uint8_t PAYLOAD[] =
{
    2, 0x01, 0x06,
    3, 0x03, 0x0F, 0x18,                        /* 180F                */
    8, 0x09, 'W', 'i', 'C', '_', '1', '2', '3', /* WiC_123             */
    5, 0x16, 0x0A, 0x18, 0x01, 0x02,            /* service data 180A   */
    5, 0xFF, 0x4C, 0x00, 0x09, 0x09,            /* company 0x004C      */
};

static bool match(const addon_ble_filter_t *f, int8_t rssi)
{
    addon_ad_parse(PAYLOAD, sizeof(PAYLOAD), &ad);
    return addon_ble_match(f, &ad, PAYLOAD, rssi);
}

void test_ble_filter_matching(void)
{
    addon_ble_filter_t f;

    addon_ble_filter_init(&f);
    TEST_ASSERT_TRUE(match(&f, -100));          /* no filter: all pass */

    /* the UUIDs: any one of them, in a list or as service data */
    TEST_ASSERT_TRUE(addon_uuid_parse("180F", &f.uuid[0]));
    f.n_uuids = 1;
    TEST_ASSERT_TRUE(match(&f, -50));
    TEST_ASSERT_TRUE(addon_uuid_parse("1234", &f.uuid[0]));
    TEST_ASSERT_FALSE(match(&f, -50));
    TEST_ASSERT_TRUE(addon_uuid_parse("180A", &f.uuid[1]));
    f.n_uuids = 2;
    TEST_ASSERT_TRUE(match(&f, -50));           /* the service data one */
    f.n_uuids = 1;
    TEST_ASSERT_FALSE(match(&f, -50));
    f.n_uuids = 0;

    /* the company id */
    f.mfg = 0x4C;
    TEST_ASSERT_TRUE(match(&f, -50));
    f.mfg = 0x4D;
    TEST_ASSERT_FALSE(match(&f, -50));
    f.mfg = 0;
    TEST_ASSERT_FALSE(match(&f, -50));
    f.mfg = -1;

    /* the name prefix */
    memcpy(f.prefix, "WiC_", 4);
    f.prefix_len = 4;
    TEST_ASSERT_TRUE(match(&f, -50));
    memcpy(f.prefix, "WiC_123", 7);
    f.prefix_len = 7;
    TEST_ASSERT_TRUE(match(&f, -50));
    memcpy(f.prefix, "WiC_1234", 8);
    f.prefix_len = 8;
    TEST_ASSERT_FALSE(match(&f, -50));          /* longer than the name */
    memcpy(f.prefix, "wic_", 4);
    f.prefix_len = 4;
    TEST_ASSERT_FALSE(match(&f, -50));          /* case matters */
    f.prefix_len = 0;

    /* the signal: the limit itself passes */
    f.has_rssi = true;
    f.rssi_min = -70;
    TEST_ASSERT_TRUE(match(&f, -70));
    TEST_ASSERT_TRUE(match(&f, -20));
    TEST_ASSERT_FALSE(match(&f, -71));

    /* every filter set must match */
    TEST_ASSERT_TRUE(addon_uuid_parse("180F", &f.uuid[0]));
    f.n_uuids = 1;
    f.mfg = 0x4C;
    TEST_ASSERT_TRUE(match(&f, -60));
    TEST_ASSERT_FALSE(match(&f, -80));
    f.mfg = 0x4D;
    TEST_ASSERT_FALSE(match(&f, -60));
}

void test_ble_filter_no_data(void)
{
    addon_ble_filter_t f;
    static const uint8_t NONE[] = { 2, 0x01, 0x06 };

    addon_ble_filter_init(&f);
    f.mfg = 0x4C;
    addon_ad_parse(NONE, sizeof(NONE), &ad);
    TEST_ASSERT_FALSE(addon_ble_match(&f, &ad, NONE, -50));
    f.mfg = -1;
    f.prefix_len = 1;
    f.prefix[0] = 'a';
    TEST_ASSERT_FALSE(addon_ble_match(&f, &ad, NONE, -50));
    f.prefix_len = 0;
    f.n_uuids = 1;
    TEST_ASSERT_FALSE(addon_ble_match(&f, &ad, NONE, -50));
}

/* ---- permissions -------------------------------------------------------------- */

static addon_manifest_t m;
static char err[80];

static esp_err_t mparse(const char *json)
{
    return addon_manifest_parse(json, strlen(json), &m, err, sizeof(err));
}

void test_ble_permissions(void)
{
    char name[24];

    TEST_ASSERT_EQUAL(ESP_OK, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble.state\"]}"));
    TEST_ASSERT_EQUAL(ADDON_PERM_BLE_STATE, m.perms.bits);
    TEST_ASSERT_TRUE(addon_perm_ble_state_ok(&m.perms));
    TEST_ASSERT_FALSE(addon_perm_ble_scan_ok(&m.perms));

    /* ble.scan includes ble.state */
    TEST_ASSERT_EQUAL(ESP_OK, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble.scan\"]}"));
    TEST_ASSERT_TRUE(addon_perm_ble_state_ok(&m.perms));
    TEST_ASSERT_TRUE(addon_perm_ble_scan_ok(&m.perms));

    /* both, with another, in the order GET /api/addons lists them */
    TEST_ASSERT_EQUAL(ESP_OK, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble.scan\","
        "\"sd\",\"ble.state\",\"ble.scan\"]}"));
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("sd", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.state", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 2, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", name);
    TEST_ASSERT_FALSE(addon_perm_name(&m.perms, 3, name, sizeof(name)));

    /* none: neither */
    TEST_ASSERT_EQUAL(ESP_OK, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"sd\"]}"));
    TEST_ASSERT_FALSE(addon_perm_ble_state_ok(&m.perms));
    TEST_ASSERT_FALSE(addon_perm_ble_scan_ok(&m.perms));
    TEST_ASSERT_FALSE(addon_perm_ble_state_ok(NULL));
    TEST_ASSERT_FALSE(addon_perm_ble_scan_ok(NULL));

    /* an unknown ble name refuses the manifest */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble.x\"]}"));
    TEST_ASSERT_EQUAL_STRING("permission \"ble.x\" is not known", err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble\"]}"));
    TEST_ASSERT_EQUAL_STRING("permission \"ble\" is not known", err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse(
        "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"ble.scan:180F\"]}"));
    TEST_ASSERT_EQUAL_STRING("permission \"ble.scan:180F\" is not known", err);
}

/* ---- GET /api/addons ----------------------------------------------------------------- */

void test_ble_list_fields(void)
{
    static char buf[4096];
    addon_info_t a;
    addon_hooks_view_t v;
    addon_out_t o = { buf, sizeof(buf), 0 };

    memset(&a, 0, sizeof(a));
    memset(&v, 0, sizeof(v));
    snprintf(a.id, sizeof(a.id), "demo");
    a.state = ADDON_STATE_RUNNING;

    /* no ble permission: no ble object */
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NULL(strstr(buf, "\"ble\""));

    a.perms.bits = ADDON_PERM_BLE_SCAN;
    a.ble_scanning = true;
    a.ble_reports = 12;
    a.ble_dropped = 3;
    a.ble_errors = 1;
    o.len = 0;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, ",\"ble\":{\"scanning\":true,\"reports\":12,"
                                     "\"dropped\":3,\"errors\":1}"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"permissions\":[\"ble.scan\"]"));

    /* state only: the object is there, not scanning */
    a.perms.bits = ADDON_PERM_BLE_STATE;
    a.ble_scanning = false;
    o.len = 0;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"ble\":{\"scanning\":false"));
}

/* ---- the options of ble.scan ---------------------------------------------------- */

void test_ble_options(void)
{
    char e[ADDON_BO_MSG];

    /* every range at its edges, and the sentence one past each */
    static const struct { const char *key; int64_t lo, hi; } R[] =
    {
        { "interval_ms", 20, 10240 }, { "window_ms", 3, 10240 },
        { "mfg", 0, 65535 }, { "rssi_min", -127, 20 }, { "max_rate", 1, 20 },
    };

    for (size_t i = 0; i < sizeof(R) / sizeof(R[0]); i++)
    {
        char want[ADDON_BO_MSG];

        TEST_ASSERT_TRUE(addon_ble_opt_int_ok(R[i].key, R[i].lo, e, sizeof(e)));
        TEST_ASSERT_TRUE(addon_ble_opt_int_ok(R[i].key, R[i].hi, e, sizeof(e)));
        snprintf(want, sizeof(want), "ble.scan: %s must be %d..%d", R[i].key,
                 (int)R[i].lo, (int)R[i].hi);
        TEST_ASSERT_FALSE(addon_ble_opt_int_ok(R[i].key, R[i].lo - 1, e, sizeof(e)));
        TEST_ASSERT_EQUAL_STRING(want, e);
        TEST_ASSERT_FALSE(addon_ble_opt_int_ok(R[i].key, R[i].hi + 1, e, sizeof(e)));
        TEST_ASSERT_EQUAL_STRING(want, e);
    }

    /* a window past the interval, or past the default interval alone */
    TEST_ASSERT_TRUE(addon_ble_opt_window_ok(200, 200, e, sizeof(e)));
    TEST_ASSERT_TRUE(addon_ble_opt_window_ok(0, 100, e, sizeof(e)));
    TEST_ASSERT_FALSE(addon_ble_opt_window_ok(200, 201, e, sizeof(e)));
    TEST_ASSERT_EQUAL_STRING("ble.scan: window_ms is longer than interval_ms", e);
    TEST_ASSERT_FALSE(addon_ble_opt_window_ok(0, 101, e, sizeof(e)));

    /* more than 4 UUIDs, a 16 character prefix */
    TEST_ASSERT_TRUE(addon_ble_opt_count_ok("uuids", 4, e, sizeof(e)));
    TEST_ASSERT_FALSE(addon_ble_opt_count_ok("uuids", 5, e, sizeof(e)));
    TEST_ASSERT_EQUAL_STRING("ble.scan: uuids holds 4 at most", e);
    TEST_ASSERT_TRUE(addon_ble_opt_count_ok("name_prefix", 15, e, sizeof(e)));
    TEST_ASSERT_FALSE(addon_ble_opt_count_ok("name_prefix", 16, e, sizeof(e)));
    TEST_ASSERT_EQUAL_STRING("ble.scan: name_prefix holds 15 characters at most", e);
    addon_ble_opt_uuid_msg(e, sizeof(e));
    TEST_ASSERT_EQUAL_STRING("ble.scan: uuids holds a text that is not a UUID", e);

    /* a wrong kind: a fraction is no integer, dup_filter is a bool */
    addon_ble_opt_type_msg(e, sizeof(e), "interval_ms", ADDON_BO_INT);
    TEST_ASSERT_EQUAL_STRING("ble.scan: interval_ms must be an integer", e);
    addon_ble_opt_type_msg(e, sizeof(e), "dup_filter", ADDON_BO_BOOL);
    TEST_ASSERT_EQUAL_STRING("ble.scan: dup_filter must be true or false", e);
    addon_ble_opt_type_msg(e, sizeof(e), "uuids", ADDON_BO_LIST);
    TEST_ASSERT_EQUAL_STRING("ble.scan: uuids must be a list of texts", e);
    addon_ble_opt_type_msg(e, sizeof(e), "name_prefix", ADDON_BO_TEXT);
    TEST_ASSERT_EQUAL_STRING("ble.scan: name_prefix must be a text", e);
}

/* every sentence a refused scan can carry, whole in the W line (2026-12-28:
   the line was 80 characters and cut the long ones) */
void test_ble_refusal_lines_whole(void)
{
    static const char *const WHY[] =
    {
        "a Bluetooth scan needs an owner name",
        "Bluetooth is off (ble_manager.enabled)",
        "scanning needs the full or custom Bluetooth RAM profile with a scan "
        "cache (ble_manager.ble_ram_profile), then a restart",
        "active scanning is not available: passive only",
        "scan interval_ms must be 20..10240 and window_ms 3..interval_ms",
        "another owner is scanning: one Bluetooth scan at a time",
        "this owner is scanning already",
        "Bluetooth is starting: try again in a moment",
        "Bluetooth is stopping",
        "a scan is already running in the controller",
        "Bluetooth is busy (a connection is being set up): try again in a moment",
        "the scan could not start (NimBLE error -2147483647)",
        "no free Bluetooth activity: a phone connection and advertising use "
        "them all",
        "another add-on is scanning: one Bluetooth scan at a time",
        "this add-on is scanning already",
        "no memory for the scan",
        "Bluetooth is not in this build",
    };
    char line[ADDON_WARN_LINE];
    char want[ADDON_WARN_LINE];

    for (size_t i = 0; i < sizeof(WHY) / sizeof(WHY[0]); i++)
    {
        int n = addon_ble_refused_text(line, sizeof(line), WHY[i]);

        snprintf(want, sizeof(want), "ble.scan refused: %s", WHY[i]);
        TEST_ASSERT_TRUE(n < (int)sizeof(line) - 1);
        TEST_ASSERT_EQUAL_STRING(want, line);
        TEST_ASSERT_EQUAL((int)strlen(WHY[i]) + 18, n);
    }

    /* the longest, with the add-on's id and the W line's own prefix, still
       fits the buffer of addon_warn (96 before) */
    TEST_ASSERT_TRUE(strlen("ble.scan refused: ") + strlen(WHY[2]) + 1 <
                     ADDON_WARN_LINE);
}
