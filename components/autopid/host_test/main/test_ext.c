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
 * @file test_ext.c
 * @brief The external-value table (2026-12-16): put / get / expiry / reuse,
 *        the cap of 18 script values beside the 6 GPS names, every refusal,
 *        a system put taking a script's name, clear, and `changed` on
 *        re-appearance. 2026-12-30: clear by the owner (script / add-on id),
 *        a 15-character id, dropping names that became parameters, and the
 *        sink / event rate of script values.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "autopid_ext_core.h"

#define SEC 1000000LL

static ap_ext_slot_t t[AP_MAX_EXTERNAL];
static int s_cap = AP_SCRIPT_VALUES_DEFAULT; /* the setting script_values_max */

static void fresh(void)
{
    memset(t, 0, sizeof(t));
    s_cap = AP_SCRIPT_VALUES_DEFAULT;
}

static int put_s(const char *n, double v, uint32_t ttl_s, int64_t now,
                 bool *ch)
{
    return ap_ext_table_put(t, AP_MAX_EXTERNAL, s_cap, n, "u", v,
                            AP_EXT_OWNER_SCRIPT, ap_ext_ttl_us(ttl_s), now,
                            ch);
}

static int put_g(const char *n, double v, int64_t now)
{
    return ap_ext_table_put(t, AP_MAX_EXTERNAL, s_cap, n, "", v,
                            AP_EXT_OWNER_SYSTEM, 0, now, NULL);
}

static int live_count(int64_t now)
{
    int c = 0;

    for (int i = 0; i < AP_MAX_EXTERNAL; i++)
    {
        c += ap_ext_live(&t[i], now) ? 1 : 0;
    }

    return c;
}

static void put_gps(void)
{
    static const char *const g[6] = {"gps_latitude", "gps_longitude",
                                     "gps_altitude", "gps_speed",
                                     "gps_heading", "gps_satellites"};

    for (int i = 0; i < 6; i++)
    {
        TEST_ASSERT_TRUE(put_g(g[i], i, 5 * SEC) >= 0);
    }
}

static void test_ext_put_get_expiry_reuse(void)
{
    bool ch = false;

    fresh();
    int s = put_s("SOC_BEST", 71.5, 120, 10 * SEC, &ch);
    TEST_ASSERT_TRUE(s >= 0);
    TEST_ASSERT_TRUE(ch);
    TEST_ASSERT_EQUAL_INT(s, ap_ext_table_find(t, AP_MAX_EXTERNAL, "SOC_BEST", 10 * SEC));
    TEST_ASSERT_EQUAL_INT64(130 * SEC, t[s].expires_us);
    TEST_ASSERT_EQUAL_STRING("u", t[s].unit);
    /* live one tick before the expiry, gone at it */
    TEST_ASSERT_EQUAL_INT(s, ap_ext_table_find(t, AP_MAX_EXTERNAL, "SOC_BEST",
                                               130 * SEC - 1));
    TEST_ASSERT_EQUAL_INT(-1, ap_ext_table_find(t, AP_MAX_EXTERNAL, "SOC_BEST", 130 * SEC));
    TEST_ASSERT_FALSE(ap_ext_live(&t[s], 130 * SEC));
    TEST_ASSERT_EQUAL_INT(0, live_count(131 * SEC));

    /* the expired slot is a free slot: another name takes it */
    TEST_ASSERT_EQUAL_INT(s, put_s("OTHER", 1, 0, 131 * SEC, NULL));
    TEST_ASSERT_EQUAL_STRING("OTHER", t[s].name);
    TEST_ASSERT_EQUAL_INT64(0, t[s].expires_us); /* ttl 0 = never */
    TEST_ASSERT_TRUE(ap_ext_live(&t[s], 100000 * SEC));
}

static void test_ext_refresh_and_changed(void)
{
    bool ch = false;

    fresh();
    int s = put_s("A", 5, 10, 0, &ch);
    TEST_ASSERT_TRUE(ch);
    TEST_ASSERT_EQUAL_INT(s, put_s("A", 5, 10, 4 * SEC, &ch));
    TEST_ASSERT_FALSE(ch);                              /* same value */
    TEST_ASSERT_EQUAL_INT64(14 * SEC, t[s].expires_us); /* refreshed */
    TEST_ASSERT_EQUAL_INT64(4 * SEC, t[s].ts_us);
    put_s("A", 6, 10, 5 * SEC, &ch);
    TEST_ASSERT_TRUE(ch);
    /* back after its expiry with the same value: changed */
    put_s("A", 6, 10, 20 * SEC, &ch);
    TEST_ASSERT_TRUE(ch);
}

static void test_ext_ttl_clamp(void)
{
    TEST_ASSERT_EQUAL_INT64(0, ap_ext_ttl_us(0));
    TEST_ASSERT_EQUAL_INT64(1 * SEC, ap_ext_ttl_us(1));
    TEST_ASSERT_EQUAL_INT64(300 * SEC, ap_ext_ttl_us(300));
    TEST_ASSERT_EQUAL_INT64(86400 * SEC, ap_ext_ttl_us(86400));
    TEST_ASSERT_EQUAL_INT64(86400 * SEC, ap_ext_ttl_us(86401));
    TEST_ASSERT_EQUAL_INT64(86400 * SEC, ap_ext_ttl_us(0xFFFFFFFFu));
}

static void put_scripts(int first, int last, int64_t now)
{
    for (int i = first; i <= last; i++)
    {
        char n[8];

        snprintf(n, sizeof(n), "S%d", i);
        TEST_ASSERT_TRUE(put_s(n, i, 60, now, NULL) >= 0);
    }
}

static void test_ext_cap_beside_gps(void)
{
    TEST_ASSERT_EQUAL_INT(70, AP_MAX_EXTERNAL);
    TEST_ASSERT_EQUAL_INT(18, AP_SCRIPT_VALUES_DEFAULT);
    fresh();
    put_gps();
    put_scripts(1, 18, 6 * SEC);
    TEST_ASSERT_EQUAL_INT(24, live_count(6 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_CAP, put_s("S19", 19, 60, 6 * SEC, NULL));
    /* a live name is updated, not counted again */
    TEST_ASSERT_TRUE(put_s("S18", 44, 60, 7 * SEC, NULL) >= 0);
    /* cleared: room for one again; expired: the same */
    TEST_ASSERT_EQUAL_INT(0, ap_ext_table_clear(t, AP_MAX_EXTERNAL, "S1", 8 * SEC));
    TEST_ASSERT_TRUE(put_s("S19", 19, 60, 8 * SEC, NULL) >= 0);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_CAP, put_s("S20", 20, 60, 8 * SEC, NULL));
    TEST_ASSERT_TRUE(put_s("S20", 20, 60, 70 * SEC, NULL) >= 0);
}

/* the setting script_values_max: its largest leaves the GPS names room, 0
   refuses every new name, and a cap lowered under what is live refuses new
   names while the live ones are still updated */
static void test_ext_cap_is_the_setting(void)
{
    fresh();
    s_cap = AP_SCRIPT_VALUES_LIMIT;
    put_scripts(1, 64, 2 * SEC);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_CAP, put_s("S65", 65, 60, 2 * SEC, NULL));
    put_gps();
    TEST_ASSERT_EQUAL_INT(70, live_count(6 * SEC));

    fresh();
    s_cap = 0;
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_CAP, put_s("S1", 1, 60, SEC, NULL));
    TEST_ASSERT_TRUE(put_g("gps_speed", 1, SEC) >= 0);

    fresh();
    put_scripts(1, 10, SEC);
    s_cap = 4;
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_CAP, put_s("S11", 11, 60, 2 * SEC, NULL));
    TEST_ASSERT_TRUE(put_s("S3", 33, 60, 2 * SEC, NULL) >= 0);
}

static void test_ext_table_full(void)
{
    fresh();

    for (int i = 0; i < AP_MAX_EXTERNAL; i++)
    {
        char n[8];

        snprintf(n, sizeof(n), "g%d", i);
        TEST_ASSERT_TRUE(put_g(n, i, SEC) >= 0);
    }

    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_FULL, put_g("one_more", 1, SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_FULL, put_s("S", 1, 5, SEC, NULL));
}

static void test_ext_system_owns_its_names(void)
{
    bool ch = false;

    fresh();
    put_gps();
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OWNED,
                          put_s("gps_latitude", 1, 60, 6 * SEC, NULL));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OWNED,
                          ap_ext_table_clear(t, AP_MAX_EXTERNAL, "gps_latitude", 6 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_NOTFOUND,
                          ap_ext_table_clear(t, AP_MAX_EXTERNAL, "nothing", 6 * SEC));
    TEST_ASSERT_EQUAL_DOUBLE(0, t[0].value);

    /* a system put takes a live script name: system wins, never expires */
    int s = put_s("X", 1, 10, 6 * SEC, &ch);
    TEST_ASSERT_EQUAL_INT(s, ap_ext_table_put(t, AP_MAX_EXTERNAL, s_cap, "X", "", 9,
                          AP_EXT_OWNER_SYSTEM, 0, 7 * SEC, &ch));
    TEST_ASSERT_TRUE(ch);
    TEST_ASSERT_EQUAL_UINT8(AP_EXT_OWNER_SYSTEM, t[s].owner);
    TEST_ASSERT_EQUAL_INT64(0, t[s].expires_us);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OWNED, put_s("X", 2, 10, 8 * SEC, NULL));
    /* and it no longer counts against the script cap */
    TEST_ASSERT_TRUE(put_s("S1", 1, 60, 8 * SEC, NULL) >= 0);
}

static void test_ext_clear(void)
{
    fresh();
    put_s("C", 1, 0, SEC, NULL);
    TEST_ASSERT_EQUAL_INT(0, ap_ext_table_clear(t, AP_MAX_EXTERNAL, "C", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(-1, ap_ext_table_find(t, AP_MAX_EXTERNAL, "C", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_NOTFOUND,
                          ap_ext_table_clear(t, AP_MAX_EXTERNAL, "C", 2 * SEC));
    /* an expired one is not found either */
    put_s("D", 1, 5, SEC, NULL);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_NOTFOUND,
                          ap_ext_table_clear(t, AP_MAX_EXTERNAL, "D", 6 * SEC));
}

static void test_ext_name_check(void)
{
    char n32[40];
    char n31[40];

    memset(n32, 'a', 32);
    n32[32] = '\0';
    memset(n31, 'b', 31);
    n31[31] = '\0';

    TEST_ASSERT_NULL(ap_ext_name_check("SOC_BEST"));
    TEST_ASSERT_NULL(ap_ext_name_check("a1_Z9"));
    TEST_ASSERT_NULL(ap_ext_name_check(n31));
    TEST_ASSERT_EQUAL_STRING("name is empty", ap_ext_name_check(NULL));
    TEST_ASSERT_EQUAL_STRING("name is empty", ap_ext_name_check(""));
    TEST_ASSERT_EQUAL_STRING("name is longer than 31 characters",
                             ap_ext_name_check(n32));
    TEST_ASSERT_EQUAL_STRING("name may hold only A-Z, a-z, 0-9 and _",
                             ap_ext_name_check("a b"));
    TEST_ASSERT_EQUAL_STRING("name may hold only A-Z, a-z, 0-9 and _",
                             ap_ext_name_check("a.b"));
    TEST_ASSERT_EQUAL_STRING("name may hold only A-Z, a-z, 0-9 and _",
                             ap_ext_name_check("a-b"));
    TEST_ASSERT_EQUAL_STRING("name may hold only A-Z, a-z, 0-9 and _",
                             ap_ext_name_check("na\xC3\xA9"));
}

/* ---- 2026-12-30: owners, shadowed names, the rate of sink and event ---- */

static int put_from(const char *from, const char *n, double v, int64_t now)
{
    int s = put_s(n, v, 0, now, NULL);

    if (s >= 0)
    {
        strlcpy(t[s].from, from, sizeof(t[s].from));
    }

    return s;
}

static int clear_from(const char *n, const char *from, int64_t now)
{
    return ap_ext_table_clear_from(t, AP_MAX_EXTERNAL, n, now, from);
}

static void test_ext_clear_only_by_the_owner(void)
{
    fresh();
    put_from("script", "A", 1, SEC);
    put_from("mesh", "B", 2, SEC);
    put_from("", "E", 3, SEC);                    /* an older caller's slot */
    put_g("gps_speed", 4, SEC);

    /* an add-on cannot clear a script's value, nor a script an add-on's */
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OTHER, clear_from("A", "mesh", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OTHER, clear_from("B", "script", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OTHER, clear_from("B", "other", 2 * SEC));
    TEST_ASSERT_TRUE(ap_ext_table_find(t, AP_MAX_EXTERNAL, "A", 2 * SEC) >= 0);
    TEST_ASSERT_TRUE(ap_ext_table_find(t, AP_MAX_EXTERNAL, "B", 2 * SEC) >= 0);

    /* the owner can; an empty from counts as the script */
    TEST_ASSERT_EQUAL_INT(0, clear_from("B", "mesh", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(0, clear_from("A", "script", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(0, clear_from("E", "script", 2 * SEC));
    put_from("mesh", "B", 2, 3 * SEC);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OTHER, clear_from("B", "", 3 * SEC));

    /* a system name and a missing one keep their answers */
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OWNED, clear_from("gps_speed", "script", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OWNED, clear_from("gps_speed", "mesh", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_NOTFOUND, clear_from("nothing", "mesh", 3 * SEC));
}

/* ids are at most 15 characters (ADDON_ID_LEN 16): from[16] holds one whole,
   and two ids that differ only at the 15th character stay two owners */
static void test_ext_from_holds_a_15_character_id(void)
{
    const char *a = "abcdefghijklmn1";
    const char *b = "abcdefghijklmn2";

    TEST_ASSERT_EQUAL_INT(15, (int)strlen(a));
    fresh();
    put_from(a, "A", 1, SEC);
    TEST_ASSERT_EQUAL_STRING(a, t[0].from);
    TEST_ASSERT_EQUAL_INT(AP_EXT_ERR_OTHER, clear_from("A", b, 2 * SEC));
    TEST_ASSERT_EQUAL_INT(0, clear_from("A", a, 2 * SEC));
}

static bool is_shadow(const char *name, void *ctx)
{
    (void)ctx;
    return strcmp(name, "POLLED") == 0 || strcmp(name, "gps_speed") == 0;
}

static void test_ext_drop_shadowed_names(void)
{
    fresh();
    put_from("script", "POLLED", 1, SEC);
    put_from("mesh", "OTHER", 2, SEC);
    put_g("gps_speed", 3, SEC);

    /* only script/add-on slots go, and only those the test names; a system
       slot of a named name stays */
    TEST_ASSERT_EQUAL_INT(1, ap_ext_table_drop_if(t, AP_MAX_EXTERNAL, 2 * SEC,
                                                  is_shadow, NULL));
    TEST_ASSERT_EQUAL_INT(-1, ap_ext_table_find(t, AP_MAX_EXTERNAL, "POLLED", 2 * SEC));
    TEST_ASSERT_TRUE(ap_ext_table_find(t, AP_MAX_EXTERNAL, "OTHER", 2 * SEC) >= 0);
    TEST_ASSERT_TRUE(ap_ext_table_find(t, AP_MAX_EXTERNAL, "gps_speed", 2 * SEC) >= 0);
    TEST_ASSERT_EQUAL_INT(0, ap_ext_table_drop_if(t, AP_MAX_EXTERNAL, 2 * SEC,
                                                  is_shadow, NULL));

    /* the freed slot counts no more against the cap */
    TEST_ASSERT_EQUAL_INT(2, live_count(2 * SEC));
    TEST_ASSERT_TRUE(put_s("POLLED", 9, 0, 3 * SEC, NULL) >= 0);
}

/* a put as the table's owner does it: the slot, then what it owes */
static ap_ext_notify_t put_n(uint8_t owner, double v, int64_t now,
                             int64_t min_event_us)
{
    bool ch = false;
    ap_ext_notify_t n;
    int s = ap_ext_table_put(t, AP_MAX_EXTERNAL, s_cap, "V", "u", v, owner, 0,
                             now, &ch);

    TEST_ASSERT_TRUE(s >= 0);
    ap_ext_table_notify(&t[s], v, ch, now, min_event_us, &n);
    return n;
}

#define MIN_EV (1 * SEC)

static void test_ext_notify_script_unchanged_value(void)
{
    ap_ext_notify_t n;

    fresh();
    n = put_n(AP_EXT_OWNER_SCRIPT, 5, 10 * SEC, MIN_EV);
    TEST_ASSERT_TRUE(n.changed && n.sink && n.event);       /* the first */

    /* a loop of the same value: nothing for 1 s, then one sink call, never
       an event */
    for (int i = 1; i < 10; i++)
    {
        n = put_n(AP_EXT_OWNER_SCRIPT, 5, 10 * SEC + i * 100000, MIN_EV);
        TEST_ASSERT_FALSE(n.changed || n.sink || n.event);
    }

    n = put_n(AP_EXT_OWNER_SCRIPT, 5, 11 * SEC, MIN_EV);    /* exactly 1 s */
    TEST_ASSERT_TRUE(n.sink);
    TEST_ASSERT_FALSE(n.changed || n.event);
    n = put_n(AP_EXT_OWNER_SCRIPT, 5, 11 * SEC + 999999, MIN_EV);
    TEST_ASSERT_FALSE(n.sink);
    n = put_n(AP_EXT_OWNER_SCRIPT, 5, 12 * SEC, MIN_EV);
    TEST_ASSERT_TRUE(n.sink);
}

static void test_ext_notify_script_event_follows_the_interval(void)
{
    ap_ext_notify_t n;

    fresh();
    put_n(AP_EXT_OWNER_SCRIPT, 1, 10 * SEC, MIN_EV);        /* event at 10 s */

    /* a changed value inside the interval: sink yes, event no */
    n = put_n(AP_EXT_OWNER_SCRIPT, 2, 10 * SEC + 500000, MIN_EV);
    TEST_ASSERT_TRUE(n.changed && n.sink);
    TEST_ASSERT_FALSE(n.event);
    n = put_n(AP_EXT_OWNER_SCRIPT, 3, 10 * SEC + 999999, MIN_EV);
    TEST_ASSERT_FALSE(n.event);

    /* the interval passed: the event carries the value then */
    n = put_n(AP_EXT_OWNER_SCRIPT, 3, 11 * SEC, MIN_EV);    /* 3 != 1 */
    TEST_ASSERT_TRUE(n.event);
    TEST_ASSERT_FALSE(n.changed);

    /* the value the last event carried again: no event */
    n = put_n(AP_EXT_OWNER_SCRIPT, 3, 13 * SEC, MIN_EV);
    TEST_ASSERT_FALSE(n.event);

    /* a short interval lets a change through at once */
    n = put_n(AP_EXT_OWNER_SCRIPT, 4, 13 * SEC + 10000, 10000);
    TEST_ASSERT_TRUE(n.event);
}

static void test_ext_notify_new_life_starts_over(void)
{
    ap_ext_notify_t n;
    bool ch = false;
    int s;

    fresh();
    s = ap_ext_table_put(t, AP_MAX_EXTERNAL, s_cap, "V", "u", 5,
                         AP_EXT_OWNER_SCRIPT, ap_ext_ttl_us(2), 10 * SEC, &ch);
    ap_ext_table_notify(&t[s], 5, ch, 10 * SEC, MIN_EV, &n);

    /* back after its expiry with the same value: changed, sink and event */
    n = put_n(AP_EXT_OWNER_SCRIPT, 5, 20 * SEC, MIN_EV);
    TEST_ASSERT_TRUE(n.changed && n.sink && n.event);
}

static void test_ext_notify_system_is_as_before(void)
{
    ap_ext_notify_t n;

    fresh();
    n = put_n(AP_EXT_OWNER_SYSTEM, 5, 10 * SEC, MIN_EV);
    TEST_ASSERT_TRUE(n.changed && n.sink && n.event);
    n = put_n(AP_EXT_OWNER_SYSTEM, 5, 10 * SEC + 1, MIN_EV);  /* every time */
    TEST_ASSERT_TRUE(n.sink);
    TEST_ASSERT_FALSE(n.changed || n.event);
    n = put_n(AP_EXT_OWNER_SYSTEM, 6, 10 * SEC + 2, MIN_EV);  /* no floor */
    TEST_ASSERT_TRUE(n.sink && n.event);
}

void run_ext_tests(void)
{
    RUN_TEST(test_ext_put_get_expiry_reuse);
    RUN_TEST(test_ext_refresh_and_changed);
    RUN_TEST(test_ext_ttl_clamp);
    RUN_TEST(test_ext_cap_beside_gps);
    RUN_TEST(test_ext_cap_is_the_setting);
    RUN_TEST(test_ext_table_full);
    RUN_TEST(test_ext_system_owns_its_names);
    RUN_TEST(test_ext_clear);
    RUN_TEST(test_ext_name_check);
    RUN_TEST(test_ext_clear_only_by_the_owner);
    RUN_TEST(test_ext_from_holds_a_15_character_id);
    RUN_TEST(test_ext_drop_shadowed_names);
    RUN_TEST(test_ext_notify_script_unchanged_value);
    RUN_TEST(test_ext_notify_script_event_follows_the_interval);
    RUN_TEST(test_ext_notify_new_life_starts_over);
    RUN_TEST(test_ext_notify_system_is_as_before);
}
