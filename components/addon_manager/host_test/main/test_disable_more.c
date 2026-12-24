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
 * @file test_disable_more.c
 * @brief Disable and enable, second file (2026-12-24, after review): the
 *        crash verdict (the lasting disable replaces the old limit when
 *        `auto_disable_crashes` is above 0), an enable while a disable is
 *        under way, the records of the failures, and the list fields.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_disable.h"

#define SEC 1000
#define MIN (60 * SEC)

static void part(const addon_info_t *a, char *buf, size_t cap)
{
    addon_out_t o = { buf, cap, 0 };
    addon_hooks_view_t v;

    memset(&v, 0, sizeof(v));
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, a, &v, true));
    buf[o.len] = '\0';
}

/* with a limit above 0 the lasting disable replaces the old limit of three
   in 10 minutes: any limit from 1 to 20 is reached, and a loop still ends */
void test_disable_judge_replaces_the_old_limit(void)
{
    addon_crashes_t c;
    addon_streak_t st;

    /* 5: no stop at the third crash, the flag at the fifth */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));

    for (int i = 1; i <= 4; i++)
    {
        TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART,
                          addon_crash_judge(&c, &st, i * 10 * SEC, 5));
    }

    TEST_ASSERT_EQUAL(ADDON_CRASH_DISABLE,
                      addon_crash_judge(&c, &st, 50 * SEC, 5));
    TEST_ASSERT_EQUAL(5, c.total);

    /* 3, the default: both would trip, the lasting one is the answer */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 10 * SEC, 3));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 20 * SEC, 3));
    TEST_ASSERT_EQUAL(ADDON_CRASH_DISABLE, addon_crash_judge(&c, &st, 30 * SEC, 3));

    /* 20, the top of the range */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));

    for (int i = 1; i < 20; i++)
    {
        TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART,
                          addon_crash_judge(&c, &st, i * 10 * SEC, 20));
    }

    TEST_ASSERT_EQUAL(ADDON_CRASH_DISABLE,
                      addon_crash_judge(&c, &st, 200 * SEC, 20));

    /* a clean run of 10 minutes starts the count again */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));
    (void)addon_crash_judge(&c, &st, 10 * SEC, 5);
    (void)addon_crash_judge(&c, &st, 20 * SEC, 5);
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART,
                      addon_crash_judge(&c, &st, 20 * SEC + 10 * MIN, 5));
    TEST_ASSERT_EQUAL(1, st.n);
}

void test_disable_judge_zero_keeps_the_old_limit(void)
{
    addon_crashes_t c;
    addon_streak_t st;

    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 10 * SEC, 0));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 20 * SEC, 0));
    TEST_ASSERT_EQUAL(ADDON_CRASH_STOP_UNTIL_BOOT,
                      addon_crash_judge(&c, &st, 30 * SEC, 0));

    /* three spread over more than 10 minutes: no stop, as before */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 0, 0));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART, addon_crash_judge(&c, &st, 5 * MIN, 0));
    TEST_ASSERT_EQUAL(ADDON_CRASH_RESTART,
                      addon_crash_judge(&c, &st, 10 * MIN + 1, 0));
}

void test_disable_plan_going_off(void)
{
    addon_op_plan_t p;

    /* an enable while a disable (the user's or the engine's) is under way */
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_RUNNING, false, false,
                      true);
    TEST_ASSERT_EQUAL(409, p.status);
    TEST_ASSERT_EQUAL_STRING("the add-on is being disabled: try again", p.error);
    TEST_ASSERT_FALSE(p.persist);

    /* not for a disable, not for an enable of an add-on that is off */
    p = addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_RUNNING, false, false,
                      true);
    TEST_ASSERT_EQUAL(200, p.status);
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_DISABLED, true, false,
                      false);
    TEST_ASSERT_EQUAL(200, p.status);
}

void test_disable_audit_failures(void)
{
    char d[32];

    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_PARTLY_REMOVED);
    TEST_ASSERT_EQUAL_STRING("hello partly removed", d);
    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_DISABLE_UNSAVED);
    TEST_ASSERT_EQUAL_STRING("hello disable unsaved", d);
    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_AUTO_UNSAVED);
    TEST_ASSERT_EQUAL_STRING("hello auto unsaved", d);

    /* the longest id and word still fit whole (31 characters) */
    TEST_ASSERT_EQUAL(31, addon_state_detail(d, sizeof(d), "abcdefghijklmno",
                                             ADDON_AUDIT_DISABLE_UNSAVED));
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmno disable unsaved", d);
}

void test_disable_list_restart_and_streak(void)
{
    static char buf[4096];
    addon_info_t a;

    memset(&a, 0, sizeof(a));
    snprintf(a.id, sizeof(a.id), "demo");
    a.state = ADDON_STATE_DISABLED;

    /* the old limit: still state disabled, but not "crashes", no streak */
    a.disabled_by = ADDON_OFF_RESTART;
    a.crashes = 9;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"disabled_by\":\"restart\""));
    TEST_ASSERT_NULL(strstr(buf, "crashes_in_a_row"));
    TEST_ASSERT_EQUAL_STRING("restart", addon_off_by_name(ADDON_OFF_RESTART));

    /* the lasting one: the streak that tripped it, next to the total */
    a.disabled_by = ADDON_OFF_CRASHES;
    a.crashes_in_a_row = 5;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"disabled_by\":\"crashes\","
                                     "\"crashes_in_a_row\":5"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"crashes\":9"));
}

/* second review (2026-12-24): the lifetime count and the streak are kept
   apart in the flag file */
void test_disable_flag_keeps_total_and_streak_apart(void)
{
    addon_flag_t f;
    addon_flag_t g;
    char buf[ADDON_FLAG_MAX];

    memset(&f, 0, sizeof(f));
    f.by = ADDON_OFF_CRASHES;
    f.crashes = 9;
    f.streak = 5;
    f.reason = ADDON_REASON_CPU;
    size_t n = addon_flag_format(&f, buf, sizeof(buf));

    TEST_ASSERT_NOT_NULL(strstr(buf, "crashes=9\nstreak=5\n"));
    addon_flag_parse(buf, n, &g);
    TEST_ASSERT_EQUAL(9, g.crashes);
    TEST_ASSERT_EQUAL(5, g.streak);

    /* a flag of the first version has no streak line: its crashes= was
       the streak */
    static const char OLD[] = "by=crashes\ncrashes=4\nreason=oom\ndetail=x\n";

    addon_flag_parse(OLD, sizeof(OLD) - 1, &g);
    TEST_ASSERT_EQUAL(4, g.crashes);
    TEST_ASSERT_EQUAL(4, g.streak);

    /* one by the user has no streak to carry over; a streak of 999 holds
       at 255 */
    static const char USER[] = "by=user\ncrashes=4\n";

    addon_flag_parse(USER, sizeof(USER) - 1, &g);
    TEST_ASSERT_EQUAL(0, g.streak);
    addon_flag_parse("by=crashes\ncrashes=70000\nstreak=999\n", 36, &g);
    TEST_ASSERT_EQUAL(65535, g.crashes);
    TEST_ASSERT_EQUAL(255, g.streak);
}

void test_disable_list_flag_on_a_refused_addon(void)
{
    static char buf[4096];
    addon_info_t a;

    memset(&a, 0, sizeof(a));
    snprintf(a.id, sizeof(a.id), "demo");
    a.state = ADDON_STATE_INVALID;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NULL(strstr(buf, "disabled_flag"));

    a.flag_saved = true;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"disabled_flag\":true"));

    /* only a refused add-on says it */
    a.state = ADDON_STATE_DISABLED;
    a.disabled_by = ADDON_OFF_USER;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NULL(strstr(buf, "disabled_flag"));
}
