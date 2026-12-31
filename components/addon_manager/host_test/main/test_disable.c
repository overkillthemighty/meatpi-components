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
 * @file test_disable.c
 * @brief Disable and enable an add-on (2026-12-24), the pure parts: the
 *        crash streak behind `auto_disable_crashes`, the flag file's text
 *        (and what a boot makes of it), the plan and the JSON answer of
 *        POST /api/addons/<id>/disable and /enable with every refusal's
 *        sentence, the routes, the security log's detail, and the new
 *        fields of GET /api/addons.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_disable.h"

#define SEC 1000
#define MIN (60 * SEC)

/* ---- the streak ---------------------------------------------------------- */

void test_disable_streak_trips_at_the_limit(void)
{
    addon_streak_t st;

    memset(&st, 0, sizeof(st));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 10 * SEC, 3));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 20 * SEC, 3));
    TEST_ASSERT_TRUE(addon_streak_crash(&st, 30 * SEC, 3));
    TEST_ASSERT_EQUAL(3, st.n);

    /* limit 1: the first crash; limit 20, the top of the range: the 20th */
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_TRUE(addon_streak_crash(&st, 5 * SEC, 1));

    memset(&st, 0, sizeof(st));

    for (int i = 1; i < 20; i++)
    {
        TEST_ASSERT_FALSE(addon_streak_crash(&st, i * 15 * SEC, 20));
    }

    TEST_ASSERT_TRUE(addon_streak_crash(&st, 20 * 15 * SEC, 20));
}

void test_disable_streak_resets_after_a_clean_run(void)
{
    addon_streak_t st;

    memset(&st, 0, sizeof(st));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 1 * SEC, 3));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 11 * SEC, 3));

    /* it ran 10 minutes without a crash: the count starts again at 1 */
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 11 * SEC + 10 * MIN, 3));
    TEST_ASSERT_EQUAL(1, st.n);
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 11 * SEC + 10 * MIN + 10 * SEC, 3));
    TEST_ASSERT_TRUE(addon_streak_crash(&st, 11 * SEC + 10 * MIN + 20 * SEC, 3));

    /* one millisecond short of 10 minutes does not reset it */
    memset(&st, 0, sizeof(st));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 1 * SEC, 3));
    TEST_ASSERT_FALSE(addon_streak_crash(&st, 1 * SEC + 10 * MIN - 1, 3));
    TEST_ASSERT_EQUAL(2, st.n);
    TEST_ASSERT_TRUE(addon_streak_crash(&st, 1 * SEC + 20 * MIN - 2, 3));

    /* crashes spread wider than that never reach 3 */
    memset(&st, 0, sizeof(st));

    for (int i = 0; i < 10; i++)
    {
        TEST_ASSERT_FALSE(addon_streak_crash(&st, (int64_t)i * 11 * MIN + 1, 3));
        TEST_ASSERT_EQUAL(1, st.n);
    }
}

void test_disable_streak_zero_is_off(void)
{
    addon_streak_t st;

    memset(&st, 0, sizeof(st));

    for (int i = 1; i <= 300; i++)       /* past the counter's own 255 */
    {
        TEST_ASSERT_FALSE(addon_streak_crash(&st, i * SEC, 0));
    }

    TEST_ASSERT_EQUAL(255, st.n);       /* held, not wrapped */
}

/* the old limit (3 within 10 minutes, until the next boot) stays, and the
   two do not fight: where both hold, the streak says "for good" */
void test_disable_streak_and_the_old_limit(void)
{
    addon_crashes_t c;
    addon_streak_t st;
    bool boot_off = false;
    bool lasting = false;

    /* a quick loop: both trip at the third crash */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));

    for (int i = 1; i <= 3; i++)
    {
        boot_off = addon_crash_record(&c, i * 10 * SEC);
        lasting = addon_streak_crash(&st, i * 10 * SEC, 3);
    }

    TEST_ASSERT_TRUE(boot_off);
    TEST_ASSERT_TRUE(lasting);

    /* the streak off (0): only the old limit, nothing is written */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));

    for (int i = 1; i <= 3; i++)
    {
        boot_off = addon_crash_record(&c, i * 10 * SEC);
        lasting = addon_streak_crash(&st, i * 10 * SEC, 0);
    }

    TEST_ASSERT_TRUE(boot_off);
    TEST_ASSERT_FALSE(lasting);

    /* a slow one, a crash every 6 minutes: the streak (limit 3) trips at
       the third, 12 minutes in; the old window of 10 minutes never does */
    memset(&c, 0, sizeof(c));
    memset(&st, 0, sizeof(st));

    for (int i = 0; i < 3; i++)
    {
        boot_off = addon_crash_record(&c, (int64_t)i * 6 * MIN);
        lasting = addon_streak_crash(&st, (int64_t)i * 6 * MIN, 3);
    }

    TEST_ASSERT_FALSE(boot_off);
    TEST_ASSERT_TRUE(lasting);
}

/* ---- the flag file -------------------------------------------------------- */

void test_disable_flag_text(void)
{
    addon_flag_t f;
    addon_flag_t g;
    char buf[ADDON_FLAG_MAX];

    memset(&f, 0, sizeof(f));
    f.by = ADDON_OFF_CRASHES;
    f.crashes = 3;
    f.reason = ADDON_REASON_EXCEPTION;
    snprintf(f.detail, sizeof(f.detail), "boom: value_error");

    size_t n = addon_flag_format(&f, buf, sizeof(buf));

    TEST_ASSERT_EQUAL_STRING("by=crashes\ncrashes=3\nstreak=0\nreason=exception\n"
                             "detail=boom: value_error\n", buf);
    TEST_ASSERT_EQUAL(strlen(buf), n);

    addon_flag_parse(buf, n, &g);
    TEST_ASSERT_EQUAL(ADDON_OFF_CRASHES, g.by);
    TEST_ASSERT_EQUAL(3, g.crashes);
    TEST_ASSERT_EQUAL(ADDON_REASON_EXCEPTION, g.reason);
    TEST_ASSERT_EQUAL_STRING("boom: value_error", g.detail);

    /* by the user, nothing else known */
    memset(&f, 0, sizeof(f));
    f.by = ADDON_OFF_USER;
    n = addon_flag_format(&f, buf, sizeof(buf));
    TEST_ASSERT_EQUAL_STRING("by=user\ncrashes=0\nstreak=0\nreason=\ndetail=\n", buf);
    addon_flag_parse(buf, n, &g);
    TEST_ASSERT_EQUAL(ADDON_OFF_USER, g.by);
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, g.reason);
    TEST_ASSERT_EQUAL_STRING("", g.detail);

    /* the longest detail and a control character in it: one line */
    memset(&f, 0, sizeof(f));
    f.by = ADDON_OFF_CRASHES;
    memset(f.detail, 'x', sizeof(f.detail) - 1);
    f.detail[3] = '\n';
    f.detail[4] = '\t';
    n = addon_flag_format(&f, buf, sizeof(buf));
    TEST_ASSERT_TRUE(n > 0 && n < ADDON_FLAG_MAX);
    addon_flag_parse(buf, n, &g);
    TEST_ASSERT_EQUAL(ADDON_DETAIL_LEN - 1, strlen(g.detail));
    TEST_ASSERT_EQUAL_CHAR(' ', g.detail[3]);
    TEST_ASSERT_EQUAL_CHAR(' ', g.detail[4]);

    /* a buffer too small gets nothing */
    TEST_ASSERT_EQUAL(0, addon_flag_format(&f, buf, 20));
}

/* a boot reads the flag file as it finds it */
void test_disable_flag_read_at_boot(void)
{
    static const char SAVED[] = "by=crashes\ncrashes=7\nreason=timeout\n"
                                "detail=on_timer ran past 2000 ms\n";
    static const char HAND[] = "by=crashes\r\nreason=oom\r\ndetail=x\r\n";
    addon_flag_t f;

    addon_flag_parse(SAVED, sizeof(SAVED) - 1, &f);
    TEST_ASSERT_EQUAL(ADDON_OFF_CRASHES, f.by);
    TEST_ASSERT_EQUAL(7, f.crashes);
    TEST_ASSERT_EQUAL(ADDON_REASON_TIMEOUT, f.reason);
    TEST_ASSERT_EQUAL_STRING("on_timer ran past 2000 ms", f.detail);

    /* CRLF lines, a missing count */
    addon_flag_parse(HAND, sizeof(HAND) - 1, &f);
    TEST_ASSERT_EQUAL(ADDON_OFF_CRASHES, f.by);
    TEST_ASSERT_EQUAL(0, f.crashes);
    TEST_ASSERT_EQUAL(ADDON_REASON_OOM, f.reason);
    TEST_ASSERT_EQUAL_STRING("x", f.detail);

    /* an empty file, a file that is not ours, an unknown reason, a count
       out of range: still off, by the user, nothing else believed */
    addon_flag_parse("", 0, &f);
    TEST_ASSERT_EQUAL(ADDON_OFF_USER, f.by);
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, f.reason);

    addon_flag_parse("hello\n=\nby\n\x01\x02", 12, &f);
    TEST_ASSERT_EQUAL(ADDON_OFF_USER, f.by);
    TEST_ASSERT_EQUAL_STRING("", f.detail);

    addon_flag_parse("by=other\ncrashes=999999\nreason=nope\n", 36, &f);
    TEST_ASSERT_EQUAL(ADDON_OFF_USER, f.by);
    TEST_ASSERT_EQUAL(65535, f.crashes);
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, f.reason);

    /* a detail longer than a slot's is skipped, not cut mid-way */
    char big[200];

    snprintf(big, sizeof(big), "by=user\ndetail=%0*d\n", 100, 7);
    addon_flag_parse(big, strlen(big), &f);
    TEST_ASSERT_EQUAL_STRING("", f.detail);
}

void test_disable_reason_names(void)
{
    TEST_ASSERT_EQUAL(ADDON_REASON_EXCEPTION, addon_reason_from_name("exception"));
    TEST_ASSERT_EQUAL(ADDON_REASON_TIMEOUT, addon_reason_from_name("timeout"));
    TEST_ASSERT_EQUAL(ADDON_REASON_CPU, addon_reason_from_name("cpu"));
    TEST_ASSERT_EQUAL(ADDON_REASON_OOM, addon_reason_from_name("oom"));
    TEST_ASSERT_EQUAL(ADDON_REASON_RECOVERY, addon_reason_from_name("recovery"));
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, addon_reason_from_name(""));
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, addon_reason_from_name("Exception"));

    for (int r = ADDON_REASON_MANIFEST; r <= ADDON_REASON_NO_PSRAM; r++)
    {
        TEST_ASSERT_EQUAL(r, addon_reason_from_name(
                                 addon_reason_name((addon_reason_t)r)));
    }

    TEST_ASSERT_EQUAL_STRING("user", addon_off_by_name(ADDON_OFF_USER));
    TEST_ASSERT_EQUAL_STRING("crashes", addon_off_by_name(ADDON_OFF_CRASHES));
    TEST_ASSERT_EQUAL_STRING("", addon_off_by_name(ADDON_OFF_NONE));
}

/* ---- the plan of a POST --------------------------------------------------- */

static void refused(addon_op_plan_t p, int status, const char *sentence)
{
    TEST_ASSERT_EQUAL(status, p.status);
    TEST_ASSERT_EQUAL_STRING(sentence, p.error);
    TEST_ASSERT_FALSE(p.persist);
    TEST_ASSERT_FALSE(p.stop);
}

void test_disable_plan_disable(void)
{
    addon_op_plan_t p;

    /* a running one is stopped, then the flag is written */
    p = addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_RUNNING, false, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_NULL(p.error);
    TEST_ASSERT_TRUE(p.stop);
    TEST_ASSERT_TRUE(p.persist);

    /* one waiting to restart after a crash, too */
    p = addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_CRASHED, false, false, false);
    TEST_ASSERT_TRUE(p.stop);
    TEST_ASSERT_TRUE(p.persist);

    /* nothing runs: the flag only (a recovery hold, a stop for sleep, an
       enable that waits for the restart, one not started yet) */
    static const addon_state_t IDLE[] =
    {
        ADDON_STATE_LOADED, ADDON_STATE_SKIPPED, ADDON_STATE_STOPPED,
        ADDON_STATE_ENABLED,
    };

    for (size_t i = 0; i < sizeof(IDLE) / sizeof(IDLE[0]); i++)
    {
        p = addon_op_plan(ADDON_OP_DISABLE, true, IDLE[i], false, false, false);
        TEST_ASSERT_EQUAL(200, p.status);
        TEST_ASSERT_FALSE(p.stop);
        TEST_ASSERT_TRUE(p.persist);
    }

    /* idempotent: already disabled with its flag written */
    p = addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_DISABLED, true, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_NULL(p.error);
    TEST_ASSERT_FALSE(p.persist);
    TEST_ASSERT_FALSE(p.stop);

    /* the engine's off-until-the-next-boot has no flag: this one makes it last */
    p = addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_DISABLED, false, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_TRUE(p.persist);
    TEST_ASSERT_FALSE(p.stop);
}

void test_disable_plan_enable(void)
{
    addon_op_plan_t p;

    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_DISABLED, true, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_NULL(p.error);
    TEST_ASSERT_TRUE(p.persist);
    TEST_ASSERT_TRUE(p.restart_needed);

    /* off until the next boot, no flag: it only goes back to enabled */
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_DISABLED, false, false, false);
    TEST_ASSERT_TRUE(p.persist);
    TEST_ASSERT_TRUE(p.restart_needed);

    /* idempotent: enabled and waiting for the restart */
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_ENABLED, false, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_FALSE(p.persist);
    TEST_ASSERT_TRUE(p.restart_needed);

    /* never disabled: nothing to do, no restart for it */
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_RUNNING, false, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_FALSE(p.persist);
    TEST_ASSERT_FALSE(p.restart_needed);

    /* a flag left on an add-on that was refused at start is cleared */
    p = addon_op_plan(ADDON_OP_ENABLE, true, ADDON_STATE_INVALID, true, false, false);
    TEST_ASSERT_EQUAL(200, p.status);
    TEST_ASSERT_TRUE(p.persist);
}

void test_disable_plan_refusals(void)
{
    static const addon_op_t OPS[] = { ADDON_OP_DISABLE, ADDON_OP_ENABLE };

    for (size_t i = 0; i < 2; i++)
    {
        /* not an add-on here, whatever else holds */
        refused(addon_op_plan(OPS[i], false, ADDON_STATE_INVALID, false, false, false),
                404, "no add-on with this id");
        refused(addon_op_plan(OPS[i], false, ADDON_STATE_INVALID, false, true, false),
                404, "no add-on with this id");

        /* uninstalled: gone after the next restart */
        refused(addon_op_plan(OPS[i], true, ADDON_STATE_REMOVED, false, false, false),
                409, "the add-on is uninstalled: it is gone after the next "
                "restart");
        refused(addon_op_plan(OPS[i], true, ADDON_STATE_REMOVED, true, true, false),
                409, "the add-on is uninstalled: it is gone after the next "
                "restart");

        /* an uninstall or a disable under way */
        refused(addon_op_plan(OPS[i], true, ADDON_STATE_RUNNING, false, true, false),
                409, "another add-on is being uninstalled, disabled or restarted: try "
                "again");
        refused(addon_op_plan(OPS[i], true, ADDON_STATE_DISABLED, true, true, false),
                409, "another add-on is being uninstalled, disabled or restarted: try "
                "again");
    }

    /* refused at start: nothing to disable */
    refused(addon_op_plan(ADDON_OP_DISABLE, true, ADDON_STATE_INVALID, false,
                          false, false),
            409, "the add-on was refused at start, so there is nothing to "
            "disable");

    /* the two 500 sentences, word for word */
    TEST_ASSERT_EQUAL_STRING("the add-on did not stop in time, but it stays off after a "
                             "restart", ADDON_ERR_STOP);
    TEST_ASSERT_EQUAL_STRING("the disabled flag could not be saved, so the "
                             "add-on was not disabled: try again", ADDON_ERR_FLAG_WRITE);
    TEST_ASSERT_EQUAL_STRING("the add-on is being disabled: try again",
                             ADDON_ERR_GOING_OFF);
    TEST_ASSERT_EQUAL_STRING("the add-on's disabled flag could not be removed, so it was "
                             "not enabled: try again",
                             ADDON_ERR_FLAG_CLEAR);
}

void test_disable_op_json(void)
{
    char buf[96];

    size_t n = addon_op_json(buf, sizeof(buf), "hello", ADDON_STATE_DISABLED,
                             -1);

    TEST_ASSERT_EQUAL_STRING("{\"id\":\"hello\",\"state\":\"disabled\"}", buf);
    TEST_ASSERT_EQUAL(strlen(buf), n);

    TEST_ASSERT_TRUE(addon_op_json(buf, sizeof(buf), "hello",
                                   ADDON_STATE_ENABLED, 1) > 0);
    TEST_ASSERT_EQUAL_STRING("{\"id\":\"hello\",\"state\":\"enabled\","
                             "\"restart_needed\":true}", buf);

    TEST_ASSERT_TRUE(addon_op_json(buf, sizeof(buf), "a_1", ADDON_STATE_RUNNING,
                                   0) > 0);
    TEST_ASSERT_EQUAL_STRING("{\"id\":\"a_1\",\"state\":\"running\","
                             "\"restart_needed\":false}", buf);

    /* it must fit whole: 15-character id, the longest state word */
    TEST_ASSERT_TRUE(addon_op_json(buf, sizeof(buf), "abcdefghijklmno",
                                   ADDON_STATE_DISABLED, 1) > 0);
    TEST_ASSERT_EQUAL(0, addon_op_json(buf, 20, "hello", ADDON_STATE_DISABLED,
                                       -1));
}

/* ---- the routes -------------------------------------------------------------- */

void test_disable_routes(void)
{
    char id[32];
    const char *q = NULL;

    TEST_ASSERT_EQUAL(ADDON_ROUTE_DISABLE,
                      addon_route_parse("/api/addons/hello/disable", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("hello", id);
    TEST_ASSERT_EQUAL(ADDON_ROUTE_ENABLE,
                      addon_route_parse("/api/addons/hello/enable", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_ENABLE,
                      addon_route_parse("/api/addons/hello/enable?x=1", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("x=1", q);

    /* what is not a route of ours */
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/hello/disabled", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/hello/enable/", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/hello/Disable", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons//disable", id,
                                        sizeof(id), &q));

    /* the others are as before */
    TEST_ASSERT_EQUAL(ADDON_ROUTE_SETTINGS,
                      addon_route_parse("/api/addons/hello/settings", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_UNINSTALL,
                      addon_route_parse("/api/addons/hello", id, sizeof(id),
                                        &q));
}

/* ---- the security log's detail ------------------------------------------------ */

void test_disable_audit_detail(void)
{
    char d[32];                         /* SECURITY_LOG_DETAIL_LEN */

    TEST_ASSERT_EQUAL(14, addon_state_detail(d, sizeof(d), "hello",
                                             ADDON_AUDIT_DISABLED));
    TEST_ASSERT_EQUAL_STRING("hello disabled", d);
    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_ENABLED);
    TEST_ASSERT_EQUAL_STRING("hello enabled", d);
    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_AUTO_DISABLED);
    TEST_ASSERT_EQUAL_STRING("hello auto_disabled", d);
    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_UNINSTALLED);
    TEST_ASSERT_EQUAL_STRING("hello uninstalled", d);

    /* a 15-character id and the longest word still fit whole */
    TEST_ASSERT_EQUAL(29, addon_state_detail(d, sizeof(d), "abcdefghijklmno",
                                             ADDON_AUDIT_AUTO_DISABLED));
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmno auto_disabled", d);

    /* a buffer too small is cut, still ended */
    char small[8];

    TEST_ASSERT_EQUAL(7, addon_state_detail(small, sizeof(small), "hello",
                                            ADDON_AUDIT_DISABLED));
    TEST_ASSERT_EQUAL_STRING("hello d", small);
}

/* ---- GET /api/addons ------------------------------------------------------------ */

static void part(const addon_info_t *a, char *buf, size_t cap)
{
    addon_out_t o = { buf, cap, 0 };
    addon_hooks_view_t v;

    memset(&v, 0, sizeof(v));
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, a, &v, true));
    buf[o.len] = '\0';
}

void test_disable_list_fields(void)
{
    static char buf[4096];
    addon_info_t a;

    memset(&a, 0, sizeof(a));
    snprintf(a.id, sizeof(a.id), "demo");
    snprintf(a.version, sizeof(a.version), "1.2");

    /* disabled by the user: its version and crash count are still there */
    a.state = ADDON_STATE_DISABLED;
    a.disabled_by = ADDON_OFF_USER;
    a.crashes = 2;
    a.reason = ADDON_REASON_EXCEPTION;
    snprintf(a.detail, sizeof(a.detail), "last words");
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"state\":\"disabled\",\"reason\":"
                                     "\"exception\",\"detail\":\"last words\""
                                     ",\"disabled_by\":\"user\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"version\":\"1.2\""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"crashes\":2"));

    /* by the engine after crashes */
    a.disabled_by = ADDON_OFF_CRASHES;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"disabled_by\":\"crashes\""));

    /* a recovery hold keeps its own state name and has no disabled_by */
    a.state = ADDON_STATE_SKIPPED;
    a.disabled_by = ADDON_OFF_NONE;
    a.reason = ADDON_REASON_RECOVERY;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"state\":\"skipped\",\"reason\":"
                                     "\"recovery\""));
    TEST_ASSERT_NULL(strstr(buf, "disabled_by"));

    /* running and enabled-again ones have none either */
    a.state = ADDON_STATE_RUNNING;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NULL(strstr(buf, "disabled_by"));
    a.state = ADDON_STATE_ENABLED;
    part(&a, buf, sizeof(buf));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"state\":\"enabled\""));
    TEST_ASSERT_NULL(strstr(buf, "disabled_by"));
}

void test_disable_state_names(void)
{
    TEST_ASSERT_EQUAL_STRING("disabled", addon_state_name(ADDON_STATE_DISABLED));
    TEST_ASSERT_EQUAL_STRING("skipped", addon_state_name(ADDON_STATE_SKIPPED));
    TEST_ASSERT_EQUAL_STRING("enabled", addon_state_name(ADDON_STATE_ENABLED));
}

/* 2026-12-30: a start refused for want of PSRAM is no crash */
void test_disable_no_psram_reason(void)
{
    TEST_ASSERT_EQUAL_STRING("no_psram", addon_reason_name(ADDON_REASON_NO_PSRAM));
    TEST_ASSERT_EQUAL(ADDON_REASON_NO_PSRAM, addon_reason_from_name("no_psram"));
    TEST_ASSERT_EQUAL(ADDON_REASON_NONE, addon_reason_from_name("no_psram "));

    TEST_ASSERT_FALSE(addon_reason_is_crash(ADDON_REASON_NO_PSRAM));
    TEST_ASSERT_TRUE(addon_reason_is_crash(ADDON_REASON_OOM));
    TEST_ASSERT_TRUE(addon_reason_is_crash(ADDON_REASON_EXCEPTION));
    TEST_ASSERT_TRUE(addon_reason_is_crash(ADDON_REASON_TIMEOUT));
    TEST_ASSERT_TRUE(addon_reason_is_crash(ADDON_REASON_CPU));
}
