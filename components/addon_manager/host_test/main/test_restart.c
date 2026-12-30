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
 * @file test_restart.c
 * @brief Restart of one add-on (2026-12-29): which states may restart, and
 *        every refusal with its exact sentence; the route, the audit word
 *        and the answer's JSON.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_restart.h"
#include "addon_uninstall.h"

static const char *check(addon_state_t st, addon_reason_t why, uint8_t off,
                         bool replaced, bool no_task)
{
    addon_restart_in_t in =
    {
        .state = st, .reason = why, .off_by = off, .replaced = replaced,
        .no_task = no_task,
    };

    return addon_restart_refusal(&in);
}

void test_restart_allowed_states(void)
{
    TEST_ASSERT_NULL(check(ADDON_STATE_RUNNING, ADDON_REASON_NONE,
                           ADDON_OFF_NONE, false, false));
    TEST_ASSERT_NULL(check(ADDON_STATE_CRASHED, ADDON_REASON_EXCEPTION,
                           ADDON_OFF_NONE, false, false));
    TEST_ASSERT_NULL(check(ADDON_STATE_CRASHED, ADDON_REASON_TIMEOUT,
                           ADDON_OFF_NONE, false, false));
    TEST_ASSERT_NULL(check(ADDON_STATE_STOPPED, ADDON_REASON_NONE,
                           ADDON_OFF_NONE, false, false));
}

void test_restart_refuses_a_turned_off_one(void)
{
    static const char S[] =
        "the add-on is turned off: turn it on with Enable on the Add-ons page, "
        "then restart the WiCAN";

    TEST_ASSERT_EQUAL_STRING(S, ADDON_ERR_RESTART_OFF);

    /* by the user, by crashes, the stop until the next boot */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_DISABLED, ADDON_REASON_NONE,
                                      ADDON_OFF_USER, false, false));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_DISABLED,
                                      ADDON_REASON_EXCEPTION,
                                      ADDON_OFF_CRASHES, false, false));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_DISABLED,
                                      ADDON_REASON_TIMEOUT, ADDON_OFF_RESTART,
                                      false, false));
    /* the engine's own disable in flight: off_by set, the state not yet */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_RUNNING, ADDON_REASON_NONE,
                                      ADDON_OFF_CRASHES, false, false));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_CRASHED,
                                      ADDON_REASON_EXCEPTION,
                                      ADDON_OFF_CRASHES, false, false));
    /* a disabled state without off_by is off all the same */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_DISABLED, ADDON_REASON_NONE,
                                      ADDON_OFF_NONE, false, false));
}

void test_restart_refuses_a_removed_one(void)
{
    TEST_ASSERT_EQUAL_STRING(
        "the add-on is uninstalled: it is gone after the next restart",
        check(ADDON_STATE_REMOVED, ADDON_REASON_NONE, ADDON_OFF_NONE, false,
              false));
    /* removed wins over a flag and a replaced folder */
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_REMOVED,
                             check(ADDON_STATE_REMOVED, ADDON_REASON_NONE,
                                   ADDON_OFF_USER, true, true));
}

void test_restart_refuses_a_replaced_folder(void)
{
    static const char S[] =
        "the add-on was updated: restart the WiCAN to start the new version";

    TEST_ASSERT_EQUAL_STRING(S, ADDON_ERR_RESTART_REPLACED);
    /* running on the old files, crashed, or parked by the replaced check */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_RUNNING, ADDON_REASON_NONE,
                                      ADDON_OFF_NONE, true, false));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_CRASHED,
                                      ADDON_REASON_EXCEPTION, ADDON_OFF_NONE,
                                      true, false));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_STOPPED, ADDON_REASON_NONE,
                                      ADDON_OFF_NONE, true, false));
}

void test_restart_refuses_one_never_started(void)
{
    static const char S[] =
        "the add-on was not started at boot: restart the WiCAN";
    static const addon_state_t NOT_STARTED[] =
    {
        ADDON_STATE_INVALID, ADDON_STATE_LOADED, ADDON_STATE_SKIPPED,
        ADDON_STATE_ENABLED,
    };

    TEST_ASSERT_EQUAL_STRING(S, ADDON_ERR_RESTART_NOT_STARTED);

    for (size_t i = 0; i < sizeof(NOT_STARTED) / sizeof(NOT_STARTED[0]); i++)
    {
        TEST_ASSERT_EQUAL_STRING(S, check(NOT_STARTED[i], ADDON_REASON_NONE,
                                          ADDON_OFF_NONE, false, false));
    }

    /* no addon_run task: whatever the state says */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_RUNNING, ADDON_REASON_NONE,
                                      ADDON_OFF_NONE, false, true));
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_STOPPED, ADDON_REASON_NONE,
                                      ADDON_OFF_NONE, false, true));
}

void test_restart_refuses_while_halted_for_sleep(void)
{
    static const char S[] =
        "the add-ons are stopped because the WiCAN is going to sleep: try again "
        "after it wakes up";

    TEST_ASSERT_EQUAL_STRING(S, ADDON_ERR_RESTART_SLEEP);
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_STOPPED, ADDON_REASON_SLEEP,
                                      ADDON_OFF_NONE, false, false));
    /* a stop for sleep before an upgrade's mark: sleep is said first */
    TEST_ASSERT_EQUAL_STRING(S, check(ADDON_STATE_STOPPED, ADDON_REASON_SLEEP,
                                      ADDON_OFF_NONE, true, false));
    /* only a STOPPED add-on's reason is sleep's */
    TEST_ASSERT_NULL(check(ADDON_STATE_RUNNING, ADDON_REASON_SLEEP,
                           ADDON_OFF_NONE, false, false));
}

void test_restart_every_state_has_one_answer(void)
{
    /* the engine's every state, with no flag: one of the four outcomes */
    for (int st = ADDON_STATE_INVALID; st <= ADDON_STATE_ENABLED; st++)
    {
        const char *r = check((addon_state_t)st, ADDON_REASON_NONE,
                              ADDON_OFF_NONE, false, false);
        bool may = (st == ADDON_STATE_RUNNING || st == ADDON_STATE_CRASHED ||
                    st == ADDON_STATE_STOPPED);

        TEST_ASSERT_EQUAL(may, r == NULL);
    }
}

void test_restart_route_audit_and_answer(void)
{
    char id[32];
    const char *q;
    char d[32];
    char json[96];

    TEST_ASSERT_EQUAL(ADDON_ROUTE_RESTART,
                      addon_route_parse("/api/addons/hello/restart", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("hello", id);
    TEST_ASSERT_EQUAL(ADDON_ROUTE_RESTART,
                      addon_route_parse("/api/addons/hello/restart?x=1", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL_STRING("x=1", q);
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/hello/restarts", id,
                                        sizeof(id), &q));
    TEST_ASSERT_EQUAL(ADDON_ROUTE_BAD,
                      addon_route_parse("/api/addons/hello/restart/x", id,
                                        sizeof(id), &q));

    (void)addon_state_detail(d, sizeof(d), "hello", ADDON_AUDIT_RESTARTED);
    TEST_ASSERT_EQUAL_STRING("hello restarted", d);

    TEST_ASSERT_GREATER_THAN(0, addon_op_json(json, sizeof(json), "hello",
                                              ADDON_STATE_RUNNING, 0));
    TEST_ASSERT_EQUAL_STRING(
        "{\"id\":\"hello\",\"state\":\"running\",\"restart_needed\":false}",
        json);
}

void test_restart_refuses_while_a_sleep_stop_waits(void)
{
    addon_restart_in_t in =
    {
        .state = ADDON_STATE_RUNNING, .reason = ADDON_REASON_NONE,
        .sleep_pending = true,
    };

    /* a running, a crashed and a stopped add-on: nothing is started */
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_RESTART_SLEEP,
                             addon_restart_refusal(&in));
    in.state = ADDON_STATE_CRASHED;
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_RESTART_SLEEP,
                             addon_restart_refusal(&in));
    in.state = ADDON_STATE_STOPPED;
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_RESTART_SLEEP,
                             addon_restart_refusal(&in));

    /* the sentences before it still win: removed, off, never started */
    in.state = ADDON_STATE_REMOVED;
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_REMOVED, addon_restart_refusal(&in));
    in.state = ADDON_STATE_DISABLED;
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_RESTART_OFF,
                             addon_restart_refusal(&in));
    in.state = ADDON_STATE_LOADED;
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_RESTART_NOT_STARTED,
                             addon_restart_refusal(&in));

    /* and it ends with the stop: the same add-on may restart again */
    in.state = ADDON_STATE_RUNNING;
    in.sleep_pending = false;
    TEST_ASSERT_NULL(addon_restart_refusal(&in));
}

void test_restart_failed_text(void)
{
    char buf[192];

    TEST_ASSERT_EQUAL(
        strlen("the add-on was stopped but did not start again (main.be is missing): "
               "restart the WiCAN to start it"),
        addon_restart_failed_text(buf, sizeof(buf), ADDON_STATE_INVALID,
                                  "main.be is missing"));
    TEST_ASSERT_EQUAL_STRING("the add-on was stopped but did not start again "
                             "(main.be is missing): restart the WiCAN to start it", buf);

    /* no detail: the state's word */
    (void)addon_restart_failed_text(buf, sizeof(buf), ADDON_STATE_CRASHED, "");
    TEST_ASSERT_EQUAL_STRING("the add-on was stopped but did not start again "
                             "(crashed): restart the WiCAN to start it", buf);
    (void)addon_restart_failed_text(buf, sizeof(buf), ADDON_STATE_STOPPED,
                                    NULL);
    TEST_ASSERT_EQUAL_STRING("the add-on was stopped but did not start again "
                             "(stopped): restart the WiCAN to start it", buf);

    /* the longest detail (63 characters) fits the answer's buffer */
    char longest[ADDON_DETAIL_LEN];

    memset(longest, 'x', sizeof(longest) - 1);
    longest[sizeof(longest) - 1] = '\0';
    TEST_ASSERT_LESS_THAN(sizeof(buf), addon_restart_failed_text(
        buf, sizeof(buf), ADDON_STATE_INVALID, longest));
    TEST_ASSERT_NOT_NULL(strstr(buf, longest));

    /* a buffer too small is cut and ends in a NUL */
    TEST_ASSERT_EQUAL(9, addon_restart_failed_text(buf, 10, ADDON_STATE_INVALID,
                                                   "x"));
    TEST_ASSERT_EQUAL_STRING("the add-o", buf);
    TEST_ASSERT_EQUAL(0, addon_restart_failed_text(buf, 0, ADDON_STATE_INVALID,
                                                   "x"));
}

void test_restart_list_field(void)
{
    static char buf[4096];
    addon_out_t o = { buf, sizeof(buf), 0 };
    addon_hooks_view_t v;
    addon_info_t a;

    memset(&v, 0, sizeof(v));
    memset(&a, 0, sizeof(a));
    snprintf(a.id, sizeof(a.id), "demo");
    a.state = ADDON_STATE_RUNNING;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"restartable\":false"));

    o.len = 0;
    a.restartable = true;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"restartable\":true"));
}
