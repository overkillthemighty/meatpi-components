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
 * @file test_ble_pick.c
 * @brief The Bluetooth device picker (2026-12-31): the value of a ble_device
 *        setting, the address with its suffix, the picked-only match, the
 *        results table, the filter, the scan request, the time rules, the
 *        JSON answers, the manifest's type and filter, the permission
 *        ble.connect:picked and the route /find.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_ble_conn.h"
#include "addon_ble_pick.h"
#include "addon_uninstall.h"

static const uint8_t A1[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x00, 0x01 };
static const uint8_t A2[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x00, 0x02 };
static const uint8_t A3[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x00, 0x03 };

/* ---- the value and the address --------------------------------------------------------- */

void test_pick_value_format(void)
{
    static const char *const GOOD[] =
    {
        "", "aa:bb:cc:00:00:01", "AA:BB:CC:00:00:01", "aa:bb:cc:00:00:01 public",
        "aa:bb:cc:00:00:01 random", "AA:BB:CC:00:00:01 Random",
    };
    static const char *const BAD[] =
    {
        " ", "aa:bb:cc:00:00", "aa:bb:cc:00:00:01 ", "aa:bb:cc:00:00:01 static",
        "aa:bb:cc:00:00:01  random", "aa:bb:cc:00:00:01 randoms",
        "aa:bb:cc:00:00:01random", "aa-bb-cc-00-00-01", "aa:bb:cc:00:00:0g",
        "aa:bb:cc:00:00:01 random x", " aa:bb:cc:00:00:01",
    };

    for (size_t i = 0; i < sizeof(GOOD) / sizeof(GOOD[0]); i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(addon_pick_value_ok(GOOD[i]), GOOD[i]);
    }

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(addon_pick_value_ok(BAD[i]), BAD[i]);
    }

    TEST_ASSERT_FALSE(addon_pick_value_ok(NULL));
    TEST_ASSERT_EQUAL(ADDON_SET_DEV_LEN, strlen("aa:bb:cc:00:00:01 random"));

    uint8_t a[6];
    int type = 7;

    TEST_ASSERT_FALSE(addon_pick_value_parse("", a, &type));
    TEST_ASSERT_FALSE(addon_pick_value_parse(NULL, a, &type));
    TEST_ASSERT_TRUE(addon_pick_value_parse("AA:BB:CC:00:00:02 random", a, &type));
    TEST_ASSERT_EQUAL(1, type);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(A2, a, 6);
    TEST_ASSERT_TRUE(addon_pick_value_parse("aa:bb:cc:00:00:02", a, NULL));
}

void test_pick_conn_addr_suffix_and_conflict(void)
{
    uint8_t a[6];
    int t = 9;

    TEST_ASSERT_TRUE(addon_conn_addr_parse("aa:bb:cc:00:00:01", a, &t));
    TEST_ASSERT_EQUAL(-1, t);                           /* none said */
    TEST_ASSERT_TRUE(addon_conn_addr_parse("aa:bb:cc:00:00:01 public", a, &t));
    TEST_ASSERT_EQUAL(0, t);
    TEST_ASSERT_TRUE(addon_conn_addr_parse("aa:bb:cc:00:00:01 random", a, &t));
    TEST_ASSERT_EQUAL(1, t);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(A1, a, 6);
    TEST_ASSERT_TRUE(addon_conn_addr_parse("aa:bb:cc:00:00:03 RANDOM", a, &t));
    TEST_ASSERT_EQUAL(1, t);

    t = 5;
    memset(a, 0x42, 6);
    TEST_ASSERT_FALSE(addon_conn_addr_parse("aa:bb:cc:00:00:01 pub", a, &t));
    TEST_ASSERT_FALSE(addon_conn_addr_parse("aa:bb:cc:00:00:01 random ", a, &t));
    TEST_ASSERT_FALSE(addon_conn_addr_parse("aa:bb:cc:00:00:0g random", a, &t));
    TEST_ASSERT_EQUAL(5, t);                            /* a refused one changes nothing */
    TEST_ASSERT_EQUAL_HEX8(0x42, a[0]);

    char m[96];

    addon_conn_msg_atype_conflict(m, sizeof(m), 1);
    TEST_ASSERT_EQUAL_STRING("ble.connect: the address says random but addr_type "
                             "says public", m);
    addon_conn_msg_atype_conflict(m, sizeof(m), 0);
    TEST_ASSERT_EQUAL_STRING("ble.connect: the address says public but addr_type "
                             "says random", m);
}

void test_pick_allowed(void)
{
    const char *vals[] = { "", "aa:bb:cc:00:00:01 random", "AA:BB:CC:00:00:02", "junk" };

    TEST_ASSERT_TRUE(addon_pick_allowed(A1, vals, 4));
    TEST_ASSERT_TRUE(addon_pick_allowed(A2, vals, 4));
    TEST_ASSERT_FALSE(addon_pick_allowed(A3, vals, 4));
    TEST_ASSERT_FALSE(addon_pick_allowed(A2, vals, 2));         /* only the first two */
    TEST_ASSERT_FALSE(addon_pick_allowed(A1, vals, 0));

    /* an empty value never matches, not even the all-zero address */
    static const uint8_t zero[6] = { 0 };
    const char *empty[] = { "", "" };

    TEST_ASSERT_FALSE(addon_pick_allowed(zero, empty, 2));
    TEST_ASSERT_FALSE(addon_pick_allowed(zero, vals, 4));

    char t[18];

    addon_pick_addr_text(t, sizeof(t), A2);
    TEST_ASSERT_EQUAL_STRING("aa:bb:cc:00:00:02", t);
}

/* ---- the results table ---------------------------------------------------------------------- */

static addon_pick_table_t tab;

static uint8_t addr_n(int n)
{
    return (uint8_t)n;
}

static void put_n(int n, int8_t rssi, const char *name)
{
    uint8_t a[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x01, addr_n(n) };

    (void)addon_pick_table_put(&tab, a, 0, rssi, name, name ? strlen(name) : 0);
}

void test_pick_table_add_update_and_names(void)
{
    addon_pick_table_reset(&tab);
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED, addon_pick_table_put(&tab, A1, 0, -70, NULL, 0));
    TEST_ASSERT_EQUAL(1, tab.n);
    TEST_ASSERT_EQUAL_STRING("", tab.dev[0].name);

    /* the strongest seen is kept; a weaker report does not lower it */
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_UPDATED, addon_pick_table_put(&tab, A1, 0, -60, "WT-01", 5));
    TEST_ASSERT_EQUAL(-60, tab.dev[0].rssi);
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_UPDATED, addon_pick_table_put(&tab, A1, 0, -80, NULL, 0));
    TEST_ASSERT_EQUAL(-60, tab.dev[0].rssi);
    TEST_ASSERT_EQUAL_STRING("WT-01", tab.dev[0].name);         /* kept once seen */
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_UPDATED, addon_pick_table_put(&tab, A1, 0, -80, "WT-02", 5));
    TEST_ASSERT_EQUAL_STRING("WT-02", tab.dev[0].name);

    /* the same address of another type is another device */
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED, addon_pick_table_put(&tab, A1, 1, -50, NULL, 0));
    TEST_ASSERT_EQUAL(2, tab.n);

    /* a name is cut at 29 characters, and shown as printable ASCII */
    char longname[40];

    memset(longname, 'n', sizeof(longname));
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED, addon_pick_table_put(&tab, A2, 0, -40, longname, 40));
    TEST_ASSERT_EQUAL(29, strlen(tab.dev[2].name));

    const char odd[] = { 'a', 0x01, (char)0xc3, 'z', 0x7f };

    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED, addon_pick_table_put(&tab, A3, 0, -41, odd, 5));
    TEST_ASSERT_EQUAL_STRING("a??z?", tab.dev[3].name);
}

void test_pick_table_full_and_order(void)
{
    addon_pick_table_reset(&tab);

    for (int i = 0; i < ADDON_PICK_DEVICES; i++)
    {
        put_n(i, (int8_t)(-90 + i), NULL);              /* -90 .. -71 */
    }

    TEST_ASSERT_EQUAL(ADDON_PICK_DEVICES, tab.n);

    /* full: not stronger than the weakest (-90): dropped */
    uint8_t a[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x01, 0x80 };

    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_DROPPED, addon_pick_table_put(&tab, a, 0, -90, "x", 1));
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_DROPPED, addon_pick_table_put(&tab, a, 0, -95, "x", 1));
    TEST_ASSERT_EQUAL(ADDON_PICK_DEVICES, tab.n);

    /* stronger: takes the weakest one's place */
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_REPLACED, addon_pick_table_put(&tab, a, 0, -89, "new", 3));
    TEST_ASSERT_EQUAL(ADDON_PICK_DEVICES, tab.n);
    TEST_ASSERT_EQUAL_HEX8(0x80, tab.dev[0].addr[5]);
    TEST_ASSERT_EQUAL_STRING("new", tab.dev[0].name);
    TEST_ASSERT_EQUAL(-89, tab.dev[0].rssi);

    /* a device held is still updated when the table is full */
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_UPDATED, addon_pick_table_put(&tab, a, 0, -10, NULL, 0));

    uint8_t order[ADDON_PICK_DEVICES];

    TEST_ASSERT_EQUAL(ADDON_PICK_DEVICES, addon_pick_table_order(&tab, order));
    TEST_ASSERT_EQUAL(0, order[0]);                     /* -10 first */
    TEST_ASSERT_EQUAL(19, order[1]);                    /* then -71 */

    for (int i = 1; i < ADDON_PICK_DEVICES; i++)
    {
        TEST_ASSERT_GREATER_OR_EQUAL(tab.dev[order[i]].rssi, tab.dev[order[i - 1]].rssi);
    }

    /* a tie keeps the order of arrival */
    addon_pick_table_reset(&tab);
    put_n(1, -60, NULL);
    put_n(2, -60, NULL);
    put_n(3, -50, NULL);
    TEST_ASSERT_EQUAL(3, addon_pick_table_order(&tab, order));
    TEST_ASSERT_EQUAL(2, order[0]);
    TEST_ASSERT_EQUAL(0, order[1]);
    TEST_ASSERT_EQUAL(1, order[2]);

    addon_pick_table_reset(&tab);
    TEST_ASSERT_EQUAL(0, addon_pick_table_order(&tab, order));
}

/* ---- the filter ------------------------------------------------------------------------------ */

static void ad_of(const uint8_t *raw, size_t n, addon_ad_t *ad)
{
    addon_ad_parse(raw, n, ad);
}

void test_pick_match(void)
{
    /* flags, complete name "WT-0001", a 16-bit UUID list 0xfff0 */
    static const uint8_t RAW[] =
    {
        2, 0x01, 0x06, 8, 0x09, 'W', 'T', '-', '0', '0', '0', '1', 3, 0x03, 0xf0, 0xff,
    };
    /* a short name "wt", no UUID */
    static const uint8_t SHORT[] = { 3, 0x08, 'w', 't' };
    static const uint8_t NONAME[] = { 2, 0x01, 0x06 };
    addon_ad_t ad;
    addon_pick_decl_t f;

    memset(&f, 0, sizeof(f));
    ad_of(NONAME, sizeof(NONAME), &ad);
    TEST_ASSERT_TRUE(addon_pick_match(&f, &ad, NONAME));        /* no filter: every device */

    /* a name prefix, any case, the complete or the short name */
    f.prefix_len = 3;
    memcpy(f.prefix, "wt-", 4);
    ad_of(RAW, sizeof(RAW), &ad);
    TEST_ASSERT_TRUE(addon_pick_match(&f, &ad, RAW));
    memcpy(f.prefix, "WT-", 4);
    TEST_ASSERT_TRUE(addon_pick_match(&f, &ad, RAW));
    memcpy(f.prefix, "WX-", 4);
    TEST_ASSERT_FALSE(addon_pick_match(&f, &ad, RAW));
    f.prefix_len = 8;                                           /* longer than the name */
    memcpy(f.prefix, "WT-00012", 9);
    TEST_ASSERT_FALSE(addon_pick_match(&f, &ad, RAW));
    f.prefix_len = 2;
    memcpy(f.prefix, "WT", 3);
    ad_of(SHORT, sizeof(SHORT), &ad);
    TEST_ASSERT_TRUE(addon_pick_match(&f, &ad, SHORT));
    ad_of(NONAME, sizeof(NONAME), &ad);
    TEST_ASSERT_FALSE(addon_pick_match(&f, &ad, NONAME));       /* no name: no match */

    /* UUIDs: any one of them */
    addon_pick_decl_t g;
    addon_uuid_t u;

    memset(&g, 0, sizeof(g));
    ad_of(RAW, sizeof(RAW), &ad);
    TEST_ASSERT_TRUE(addon_uuid_parse("1234", &u));
    memcpy(g.uuid[0], u.b, 16);
    g.n_uuids = 1;
    TEST_ASSERT_FALSE(addon_pick_match(&g, &ad, RAW));
    TEST_ASSERT_TRUE(addon_uuid_parse("FFF0", &u));
    memcpy(g.uuid[1], u.b, 16);
    g.n_uuids = 2;
    TEST_ASSERT_TRUE(addon_pick_match(&g, &ad, RAW));

    /* both given: both must match */
    g.prefix_len = 3;
    memcpy(g.prefix, "wt-", 4);
    TEST_ASSERT_TRUE(addon_pick_match(&g, &ad, RAW));
    memcpy(g.prefix, "ab-", 4);
    TEST_ASSERT_FALSE(addon_pick_match(&g, &ad, RAW));
}

void test_pick_scan_params_have_priority(void)
{
    addon_ble_sp_t p, dflt, lazy, merged;

    addon_pick_scan_params(&p);
    TEST_ASSERT_EQUAL(20, p.interval_ms);
    TEST_ASSERT_EQUAL(20, p.window_ms);                 /* continuous */
    TEST_ASSERT_FALSE(p.dup_filter);

    /* the busiest request wins the merge: the add-ons' own never beat it */
    addon_ble_sp_t def_req = { 0, 0, true };
    addon_ble_sp_t lazy_req = { 1000, 30, true };

    addon_ble_sp_resolve(&def_req, &dflt);
    addon_ble_sp_resolve(&lazy_req, &lazy);

    addon_ble_sp_t subs[ADDON_BLE_REQ_MAX] = { dflt, lazy, p };

    TEST_ASSERT_EQUAL(ADDON_BLE_SUBS_MAX + 1, ADDON_BLE_REQ_MAX);
    TEST_ASSERT_TRUE(addon_ble_sp_merge(subs, 3, &merged));
    TEST_ASSERT_EQUAL(20, merged.interval_ms);
    TEST_ASSERT_EQUAL(20, merged.window_ms);
    TEST_ASSERT_FALSE(merged.dup_filter);               /* the add-ons dedupe in software */

    /* the picker alone, then it leaves: the add-ons' merge again */
    TEST_ASSERT_TRUE(addon_ble_sp_merge(subs, 2, &merged));
    TEST_ASSERT_EQUAL(100, merged.interval_ms);
    TEST_ASSERT_TRUE(merged.dup_filter);

    /* the picker leaves while the controller runs 20/20: it follows the add-ons */
    addon_ble_sp_t want;

    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_RESTART, addon_ble_ctl_plan(true, &p, subs, 2, &want));
    TEST_ASSERT_EQUAL(100, want.interval_ms);
    TEST_ASSERT_EQUAL(30, want.window_ms);
    /* the last one leaves: the controller stops; the picker alone starts it */
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_STOP, addon_ble_ctl_plan(true, &p, subs, 0, &want));
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_START, addon_ble_ctl_plan(false, &p, &p, 1, &want));
    TEST_ASSERT_EQUAL(20, want.interval_ms);
}

/* ---- time ------------------------------------------------------------------------------------ */

void test_pick_time_rules(void)
{
    TEST_ASSERT_EQUAL(ADDON_PICK_GOING, addon_pick_ended(1000, 31000, 1000));
    TEST_ASSERT_EQUAL(ADDON_PICK_GOING, addon_pick_ended(11000, 31000, 1000));   /* 10 s: not yet */
    TEST_ASSERT_EQUAL(ADDON_PICK_IDLE, addon_pick_ended(11001, 31000, 1000));
    TEST_ASSERT_EQUAL(ADDON_PICK_GOING, addon_pick_ended(30999, 31000, 25000));
    TEST_ASSERT_EQUAL(ADDON_PICK_TIMEOUT, addon_pick_ended(31000, 31000, 30000));
    TEST_ASSERT_EQUAL(ADDON_PICK_TIMEOUT, addon_pick_ended(40000, 31000, 39999));

    TEST_ASSERT_EQUAL(30, addon_pick_left_s(1000, 31000));
    TEST_ASSERT_EQUAL(30, addon_pick_left_s(1001, 31000));      /* rounded up */
    TEST_ASSERT_EQUAL(1, addon_pick_left_s(30999, 31000));
    TEST_ASSERT_EQUAL(0, addon_pick_left_s(31000, 31000));
    TEST_ASSERT_EQUAL(0, addon_pick_left_s(32000, 31000));
}

/* ---- a POST's request ---------------------------------------------------------------- */

void test_pick_request_fate(void)
{
    /* not taken: nothing waits, or its POST gave up on it */
    TEST_ASSERT_FALSE(addon_pick_req_takeable(false, 5, 0));
    TEST_ASSERT_TRUE(addon_pick_req_takeable(true, 5, 0));
    TEST_ASSERT_FALSE(addon_pick_req_takeable(true, 5, 5));
    TEST_ASSERT_TRUE(addon_pick_req_takeable(true, 5, 4));      /* an older give-up */
    TEST_ASSERT_TRUE(addon_pick_req_takeable(true, 6, 5));

    /* taken, started: live, abandoned while the scan started, replaced by a newer one */
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_LIVE, addon_pick_req_fate(5, 5, 0));
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_LIVE, addon_pick_req_fate(5, 5, 4));
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_ABANDONED, addon_pick_req_fate(5, 5, 5));
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_REPLACED, addon_pick_req_fate(5, 6, 0));
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_REPLACED, addon_pick_req_fate(5, 7, 6));
    /* both abandoned and replaced: it gave up */
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_ABANDONED, addon_pick_req_fate(5, 6, 5));
    TEST_ASSERT_EQUAL(ADDON_PICK_REQ_LIVE, addon_pick_req_fate(0xffffffffu, 0xffffffffu, 0));
}

/* ---- the answers ----------------------------------------------------------------------------- */

static cJSON *parse_json(const char *s)
{
    cJSON *o = cJSON_Parse(s);

    TEST_ASSERT_NOT_NULL_MESSAGE(o, s);
    return o;
}

void test_pick_json_answers(void)
{
    static char out[ADDON_PICK_JSON_MAX];
    addon_pick_view_t v = { false, NULL, 0, NULL, NULL };

    /* no picker: the page's "nothing" */
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json(out, sizeof(out), &v));
    TEST_ASSERT_EQUAL_STRING("{\"scanning\":false,\"devices\":[]}", out);

    addon_pick_table_reset(&tab);
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED,
                      addon_pick_table_put(&tab, A1, 1, -61, "WT-\"01\\", 7));
    TEST_ASSERT_EQUAL(ADDON_PICK_PUT_ADDED, addon_pick_table_put(&tab, A2, 0, -40, NULL, 0));
    v = (addon_pick_view_t){ true, "fridge", 12, NULL, &tab };
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json(out, sizeof(out), &v));

    cJSON *o = parse_json(out);
    const cJSON *d = cJSON_GetObjectItem(o, "devices");

    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(o, "scanning")));
    TEST_ASSERT_EQUAL_STRING("fridge", cJSON_GetObjectItem(o, "key")->valuestring);
    TEST_ASSERT_EQUAL(12, cJSON_GetObjectItem(o, "left_s")->valueint);
    TEST_ASSERT_NULL(cJSON_GetObjectItem(o, "error"));
    TEST_ASSERT_EQUAL(2, cJSON_GetArraySize(d));
    /* strongest first */
    TEST_ASSERT_EQUAL_STRING("aa:bb:cc:00:00:02",
                             cJSON_GetObjectItem(cJSON_GetArrayItem(d, 0), "addr")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(cJSON_GetArrayItem(d, 0), "random")));
    TEST_ASSERT_EQUAL_STRING(
        "", cJSON_GetObjectItem(cJSON_GetArrayItem(d, 0), "name")->valuestring);
    TEST_ASSERT_EQUAL(-61, cJSON_GetObjectItem(cJSON_GetArrayItem(d, 1), "rssi")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(cJSON_GetArrayItem(d, 1), "random")));
    TEST_ASSERT_EQUAL_STRING("WT-\"01\\",
                             cJSON_GetObjectItem(cJSON_GetArrayItem(d, 1), "name")->valuestring);
    cJSON_Delete(o);

    /* an ended search with its error, the sentence escaped */
    v = (addon_pick_view_t){ false, "fridge", 0, "Bluetooth said \"no\"", &tab };
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json(out, sizeof(out), &v));
    o = parse_json(out);
    TEST_ASSERT_EQUAL_STRING("Bluetooth said \"no\"", cJSON_GetObjectItem(o, "error")->valuestring);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(o, "scanning")));
    cJSON_Delete(o);

    v.error = "";
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json(out, sizeof(out), &v));
    o = parse_json(out);
    TEST_ASSERT_NULL(cJSON_GetObjectItem(o, "error"));      /* only when it failed */
    cJSON_Delete(o);

    /* the worst case fits the buffer: 20 devices of quote-heavy names */
    addon_pick_table_reset(&tab);

    char name[ADDON_PICK_NAME_MAX + 1];

    memset(name, '"', ADDON_PICK_NAME_MAX);

    for (int i = 0; i < ADDON_PICK_DEVICES; i++)
    {
        uint8_t a[6] = { 0xaa, 0xbb, 0xcc, 0x00, 0x01, addr_n(i) };

        (void)addon_pick_table_put(&tab, a, 1, (int8_t)(-100 + i), name, ADDON_PICK_NAME_MAX);
    }

    char err[160];

    memset(err, '"', sizeof(err) - 1);
    err[sizeof(err) - 1] = '\0';
    v = (addon_pick_view_t){ true, "abcdefghijklmno", 30, err, &tab };
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json(out, sizeof(out), &v));
    o = parse_json(out);
    TEST_ASSERT_EQUAL(ADDON_PICK_DEVICES, cJSON_GetArraySize(cJSON_GetObjectItem(o, "devices")));
    cJSON_Delete(o);

    /* too small a buffer is no answer, never a cut one */
    TEST_ASSERT_EQUAL(0, addon_pick_json(out, 40, &v));

    /* the 202 */
    TEST_ASSERT_GREATER_THAN(0, addon_pick_json_started(out, sizeof(out), "fridge", 30));
    TEST_ASSERT_EQUAL_STRING("{\"scanning\":true,\"key\":\"fridge\",\"left_s\":30}", out);
    TEST_ASSERT_EQUAL(0, addon_pick_json_started(out, 10, "fridge", 30));
}

/* ---- the route ------------------------------------------------------------------------------- */

void test_pick_route_find(void)
{
    char id[32];
    const char *q;

    TEST_ASSERT_EQUAL(ADDON_ROUTE_FIND,
                      addon_route_parse("/api/addons/probe/find", id, sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("probe", id);
    TEST_ASSERT_EQUAL(ADDON_ROUTE_FIND,
                      addon_route_parse("/api/addons/probe/find?x=1", id, sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("x=1", q);
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/probe/finds", id, sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/probe/find/x", id, sizeof(id), &q));
}

void test_pick_sentences(void)
{
    char m[96];

    addon_pick_msg_not_device(m, sizeof(m), "fridge", "probe");
    TEST_ASSERT_EQUAL_STRING("fridge is not a ble_device setting of probe", m);
    TEST_ASSERT_EQUAL_STRING("Bluetooth is off: turn it on under Settings, Bluetooth",
                             ADDON_PICK_ERR_OFF);
    TEST_ASSERT_EQUAL_STRING("add-ons are not running: nothing can look for devices",
                             ADDON_PICK_ERR_NO_TASK);
    TEST_ASSERT_EQUAL_STRING("another settings page started a search", ADDON_PICK_ERR_REPLACED);
    TEST_ASSERT_EQUAL_STRING("Bluetooth ended the scan", ADDON_PICK_ERR_ENDED);
    TEST_ASSERT_EQUAL_STRING("this add-on may connect only to the devices "
                             "picked in its settings", ADDON_CONN_ERR_PICKED_ONLY);
    TEST_ASSERT_EQUAL_STRING("not now, the settings page is looking for "
                             "devices (at most 30 s)", ADDON_CONN_ERR_PICKING);
}
