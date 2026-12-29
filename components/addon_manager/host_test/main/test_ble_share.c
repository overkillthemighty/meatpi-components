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
 * @file test_ble_share.c
 * @brief The rules of the shared Bluetooth scan (v1.1, 2026-12-28): the
 *        union of the subscriptions, the controller's restarts, the
 *        software duplicate filter, each subscription's own filter, the cap
 *        and its sentence.
 */
#include <string.h>

#include "unity.h"

#include "addon_ble.h"

static addon_ble_sp_t sp(uint16_t interval, uint16_t window, bool dup)
{
    addon_ble_sp_t r = { interval, window, dup };

    return r;
}

void test_share_resolve_defaults(void)
{
    addon_ble_sp_t in = sp(0, 0, false), out;

    addon_ble_sp_resolve(&in, &out);
    TEST_ASSERT_EQUAL_UINT16(100, out.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(30, out.window_ms);

    in = sp(20, 0, true);               /* a short interval caps the window */
    addon_ble_sp_resolve(&in, &out);
    TEST_ASSERT_EQUAL_UINT16(20, out.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(20, out.window_ms);
    TEST_ASSERT_TRUE(out.dup_filter);

    in = sp(500, 0, false);
    addon_ble_sp_resolve(&in, &out);
    TEST_ASSERT_EQUAL_UINT16(30, out.window_ms);

    in = sp(0, 50, false);              /* the window as asked */
    addon_ble_sp_resolve(&in, &out);
    TEST_ASSERT_EQUAL_UINT16(100, out.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(50, out.window_ms);
}

void test_share_merge_union(void)
{
    addon_ble_sp_t m;
    addon_ble_sp_t one[1] = { sp(100, 30, false) };

    TEST_ASSERT_FALSE(addon_ble_sp_merge(one, 0, &m));
    TEST_ASSERT_TRUE(addon_ble_sp_merge(one, 1, &m));
    TEST_ASSERT_TRUE(addon_ble_sp_same(&m, &one[0]));

    /* the highest duty wins: 50/100 over 30/100 and 100/1000 */
    addon_ble_sp_t a[3] = { sp(100, 30, true), sp(100, 50, true),
                            sp(1000, 100, true) };

    TEST_ASSERT_TRUE(addon_ble_sp_merge(a, 3, &m));
    TEST_ASSERT_EQUAL_UINT16(100, m.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(50, m.window_ms);
    TEST_ASSERT_TRUE(m.dup_filter);

    /* a tie in duty: the shorter interval (30/100 = 300/1000) */
    addon_ble_sp_t t[2] = { sp(1000, 300, false), sp(100, 30, false) };

    TEST_ASSERT_TRUE(addon_ble_sp_merge(t, 2, &m));
    TEST_ASSERT_EQUAL_UINT16(100, m.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(30, m.window_ms);

    /* the same tie in the other order */
    addon_ble_sp_t u[2] = { sp(100, 30, false), sp(1000, 300, false) };

    TEST_ASSERT_TRUE(addon_ble_sp_merge(u, 2, &m));
    TEST_ASSERT_EQUAL_UINT16(100, m.interval_ms);

    /* window and interval come from the same subscription */
    addon_ble_sp_t w[2] = { sp(20, 20, false), sp(10240, 100, false) };

    TEST_ASSERT_TRUE(addon_ble_sp_merge(w, 2, &m));
    TEST_ASSERT_EQUAL_UINT16(20, m.interval_ms);
    TEST_ASSERT_EQUAL_UINT16(20, m.window_ms);

    /* the duplicate filter: on only when every one asks */
    addon_ble_sp_t d[3] = { sp(100, 30, true), sp(100, 30, true),
                            sp(100, 30, false) };

    TEST_ASSERT_TRUE(addon_ble_sp_merge(d, 2, &m));
    TEST_ASSERT_TRUE(m.dup_filter);
    TEST_ASSERT_TRUE(addon_ble_sp_merge(d, 3, &m));
    TEST_ASSERT_FALSE(m.dup_filter);
}

void test_share_join_leave_restarts(void)
{
    addon_ble_sp_t cur = sp(0, 0, false), want = sp(0, 0, false);
    addon_ble_sp_t subs[ADDON_BLE_SUBS_MAX] = { { 0, 0, false } };

    /* nobody: nothing to do, and a stop when it runs */
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_KEEP,
                      addon_ble_ctl_plan(false, &cur, subs, 0, &want));
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_STOP,
                      addon_ble_ctl_plan(true, &cur, subs, 0, &want));

    /* the first joins: start with its parameters */
    subs[0] = sp(100, 30, false);
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_START,
                      addon_ble_ctl_plan(false, &cur, subs, 1, &want));
    TEST_ASSERT_TRUE(addon_ble_sp_same(&want, &subs[0]));
    cur = want;

    /* the same parameters: no restart */
    subs[1] = sp(100, 30, false);
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_KEEP,
                      addon_ble_ctl_plan(true, &cur, subs, 2, &want));

    /* a busier one joins: a restart with its parameters */
    subs[2] = sp(100, 60, false);
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_RESTART,
                      addon_ble_ctl_plan(true, &cur, subs, 3, &want));
    TEST_ASSERT_EQUAL_UINT16(60, want.window_ms);
    cur = want;

    /* it leaves: a restart back; a quiet one leaving changes nothing */
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_RESTART,
                      addon_ble_ctl_plan(true, &cur, subs, 2, &want));
    TEST_ASSERT_EQUAL_UINT16(30, want.window_ms);
    cur = want;
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_KEEP,
                      addon_ble_ctl_plan(true, &cur, subs, 1, &want));

    /* the controller's filter: one that does not ask for it joins a set
       that does, so it goes off; when it leaves it comes back */
    subs[0] = sp(100, 30, true);
    cur = sp(100, 30, true);
    subs[1] = sp(100, 30, false);
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_RESTART,
                      addon_ble_ctl_plan(true, &cur, subs, 2, &want));
    TEST_ASSERT_FALSE(want.dup_filter);
    cur = want;
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_RESTART,
                      addon_ble_ctl_plan(true, &cur, subs, 1, &want));
    TEST_ASSERT_TRUE(want.dup_filter);

    /* the last one leaves */
    TEST_ASSERT_EQUAL(ADDON_BLE_CTL_STOP,
                      addon_ble_ctl_plan(true, &want, subs, 0, &want));
}

void test_share_software_dup(void)
{
    TEST_ASSERT_TRUE(addon_ble_sw_dup(true, false));
    TEST_ASSERT_FALSE(addon_ble_sw_dup(true, true));    /* the controller does */
    TEST_ASSERT_FALSE(addon_ble_sw_dup(false, false));  /* wants every report */
    TEST_ASSERT_FALSE(addon_ble_sw_dup(false, true));

    static addon_seen_t seen;
    const uint8_t a[6] = { 1, 2, 3, 4, 5, 6 };
    const uint8_t b[6] = { 1, 2, 3, 4, 5, 7 };

    addon_seen_reset(&seen);
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 0));
    TEST_ASSERT_FALSE(addon_seen_add(&seen, a, 0));
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 1));      /* another type */
    TEST_ASSERT_TRUE(addon_seen_add(&seen, b, 0));
    TEST_ASSERT_FALSE(addon_seen_add(&seen, b, 0));

    /* a new scan starts over */
    addon_seen_reset(&seen);
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 0));
}

void test_share_seen_set_full(void)
{
    static addon_seen_t seen;
    uint8_t x[6] = { 9, 9, 9, 9, 0, 0 };

    addon_seen_reset(&seen);

    for (int i = 0; i < ADDON_BLE_SEEN; i++)
    {
        x[5] = (uint8_t)i;
        TEST_ASSERT_TRUE(addon_seen_add(&seen, x, 0));
    }

    TEST_ASSERT_EQUAL_UINT8(ADDON_BLE_SEEN, seen.n);

    for (int i = 0; i < ADDON_BLE_SEEN; i++)            /* all still known */
    {
        x[5] = (uint8_t)i;
        TEST_ASSERT_FALSE(addon_seen_add(&seen, x, 0));
    }

    /* the 65th: new, and it takes the place of the oldest (0) */
    x[5] = 200;
    TEST_ASSERT_TRUE(addon_seen_add(&seen, x, 0));
    TEST_ASSERT_EQUAL_UINT8(ADDON_BLE_SEEN, seen.n);
    TEST_ASSERT_FALSE(addon_seen_add(&seen, x, 0));
    x[5] = 1;
    TEST_ASSERT_FALSE(addon_seen_add(&seen, x, 0));     /* 1 is still there */
    x[5] = 0;
    TEST_ASSERT_TRUE(addon_seen_add(&seen, x, 0));      /* 0 was forgotten */

    /* and now 1 is the oldest */
    x[5] = 201;
    TEST_ASSERT_TRUE(addon_seen_add(&seen, x, 0));
    x[5] = 1;
    TEST_ASSERT_TRUE(addon_seen_add(&seen, x, 0));
}

void test_share_cap_and_sentences(void)
{
    TEST_ASSERT_NULL(addon_ble_join_check(0, false));
    TEST_ASSERT_NULL(addon_ble_join_check(3, false));
    TEST_ASSERT_EQUAL_STRING(
        "4 add-ons are scanning already: the most that can share the scan",
        addon_ble_join_check(4, false));
    TEST_ASSERT_EQUAL_STRING(
        "4 add-ons are scanning already: the most that can share the scan",
        addon_ble_join_check(7, false));
    TEST_ASSERT_EQUAL_STRING("this add-on is scanning already",
                             addon_ble_join_check(1, true));
    TEST_ASSERT_EQUAL_STRING("this add-on is scanning already",
                             addon_ble_join_check(4, true));    /* first */

    /* the W line keeps the whole sentence */
    char line[ADDON_WARN_LINE];
    int n = addon_ble_refused_text(line, sizeof(line),
                                   addon_ble_join_check(4, false));

    TEST_ASSERT_EQUAL_STRING("ble.scan refused: 4 add-ons are scanning already: "
                             "the most that can share the scan", line);
    TEST_ASSERT_EQUAL((int)strlen(line), n);
}

static const uint8_t TEMP[] =           /* a thermometer: name, a company    */
{
    2, 0x01, 0x06,
    9, 0x09, 'W', 'o', 'T', 'h', 'e', 'r', 'm', 'o',
    5, 0xFF, 0x69, 0x09, 0x01, 0x02,
};

static const uint8_t BEACON[] =         /* a beacon: Apple, no name          */
{
    2, 0x01, 0x06,
    5, 0xFF, 0x4C, 0x00, 0x09, 0x09,
};

void test_share_each_filter_gets_its_matches(void)
{
    addon_ble_filter_t fa, fb, fc;

    addon_ble_filter_init(&fa);                 /* by name                   */
    fa.prefix_len = 3;
    memcpy(fa.prefix, "WoT", 4);
    addon_ble_filter_init(&fb);                 /* by company                */
    fb.mfg = 0x4C;
    addon_ble_filter_init(&fc);                 /* none: every report        */

    addon_ad_t at, ab;

    addon_ad_parse(TEMP, sizeof(TEMP), &at);
    addon_ad_parse(BEACON, sizeof(BEACON), &ab);

    /* the thermometer reaches a and c, the beacon b and c */
    TEST_ASSERT_TRUE(addon_ble_match(&fa, &at, TEMP, -50));
    TEST_ASSERT_FALSE(addon_ble_match(&fb, &at, TEMP, -50));
    TEST_ASSERT_TRUE(addon_ble_match(&fc, &at, TEMP, -50));
    TEST_ASSERT_FALSE(addon_ble_match(&fa, &ab, BEACON, -50));
    TEST_ASSERT_TRUE(addon_ble_match(&fb, &ab, BEACON, -50));
    TEST_ASSERT_TRUE(addon_ble_match(&fc, &ab, BEACON, -50));
}

void test_share_tables_are_apart(void)
{
    static addon_bq_t qa, qb;
    addon_ble_rep_t r;

    memset(&r, 0, sizeof(r));
    addon_bq_reset(&qa);
    addon_bq_reset(&qb);

    /* the same address held in two add-ons' tables: each keeps its latest,
       and taking from one leaves the other's */
    r.addr[5] = 1;
    r.rssi = -40;
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&qa, &r));
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&qb, &r));
    r.rssi = -41;
    TEST_ASSERT_EQUAL(ADDON_BQ_REPLACED, addon_bq_put(&qa, &r));

    addon_ble_rep_t o;

    TEST_ASSERT_TRUE(addon_bq_take(&qa, &o));
    TEST_ASSERT_EQUAL_INT8(-41, o.rssi);
    TEST_ASSERT_FALSE(addon_bq_pending(&qa));
    TEST_ASSERT_TRUE(addon_bq_take(&qb, &o));
    TEST_ASSERT_EQUAL_INT8(-40, o.rssi);
}

void test_share_seen_once_per_controller_scan(void)
{
    static addon_seen_t seen;
    const uint8_t a[6] = { 1, 2, 3, 4, 5, 6 };

    addon_seen_reset(&seen);
    TEST_ASSERT_FALSE(addon_seen_epoch(&seen, 0));      /* the first, nothing held */
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 0));
    TEST_ASSERT_FALSE(addon_seen_epoch(&seen, 0));      /* the same scan */
    TEST_ASSERT_FALSE(addon_seen_add(&seen, a, 0));

    /* the controller scan started again (ours or the arbiter's): over */
    TEST_ASSERT_TRUE(addon_seen_epoch(&seen, 1));
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 0));
    TEST_ASSERT_FALSE(addon_seen_add(&seen, a, 0));
    TEST_ASSERT_FALSE(addon_seen_epoch(&seen, 1));
    TEST_ASSERT_TRUE(addon_seen_epoch(&seen, 7));       /* any change counts */
    TEST_ASSERT_TRUE(addon_seen_add(&seen, a, 0));

    /* a reset by hand keeps the epoch: no second reset for the same scan */
    addon_seen_reset(&seen);
    TEST_ASSERT_FALSE(addon_seen_epoch(&seen, 7));
}

void test_share_failed_join(void)
{
    TEST_ASSERT_EQUAL(ADDON_BLE_FAIL_NOTHING, addon_ble_join_failed(false, false));
    TEST_ASSERT_EQUAL(ADDON_BLE_FAIL_NOTHING, addon_ble_join_failed(false, true));
    TEST_ASSERT_EQUAL(ADDON_BLE_FAIL_PUT_BACK, addon_ble_join_failed(true, true));
    TEST_ASSERT_EQUAL(ADDON_BLE_FAIL_END_ALL, addon_ble_join_failed(true, false));
}

/* the memory of a refused join: addon_ble_start() asks addon_mem_admit(),
   which charges nothing, and charges addon_mem_account() only once the
   scan runs, so a refusal frees its table without un-charging */
void test_share_refused_join_keeps_the_charge(void)
{
    addon_mem_t m = { .cap = 4000, .enforce = true };

    addon_mem_account(&m, 0, 1200);                     /* a running scan */

    for (int i = 0; i < 10; i++)
    {
        TEST_ASSERT_TRUE(addon_mem_admit(&m, 1200));    /* a join, then refused */
    }

    TEST_ASSERT_EQUAL(1200, m.used);
    addon_mem_account(&m, 0, 1200);                     /* a join that worked */
    TEST_ASSERT_EQUAL(2400, m.used);
    addon_mem_account(&m, 1200, 0);                     /* it leaves */
    TEST_ASSERT_EQUAL(1200, m.used);
}
