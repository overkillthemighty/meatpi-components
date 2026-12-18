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
 * @file test_recovery_core.c
 * @brief Host tests of recovery mode's pure half: which starts hold, and
 *        the acknowledgement of a stored report.
 */
#include <string.h>

#include "unity.h"

#include "restart_tracker_private.h"

static restart_tracker_report_t s_report;

static void report_of(const char *task)
{
    memset(&s_report, 0, sizeof(s_report));
    s_report.stored_unix = 1797566491; /* 2026-12-18 04:01:31 UTC */
    s_report.streak = 3;
    s_report.parked = true;
    strcpy(s_report.firmware, "6.0.0-beta.1706");
    s_report.crash.sequence = 7;
    s_report.crash.pc = 0x42165005;
    s_report.crash.uptime_s = 5;
    strcpy(s_report.crash.task, task);
}

void test_recovery_a_streak_holds(void)
{
    TEST_ASSERT_EQUAL(RT_RECOVERY_STREAK, rt_recovery_decide(1, NULL, "addon_run", 0));
    TEST_ASSERT_EQUAL(RT_RECOVERY_STREAK, rt_recovery_decide(3, NULL, NULL, 0));
    report_of("IDLE");
    TEST_ASSERT_EQUAL(RT_RECOVERY_STREAK, rt_recovery_decide(2, &s_report, "addon_run", 0));
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, NULL, "addon_run", 0));
}

void test_recovery_the_report_holds_until_acknowledged(void)
{
    /* the car on 2026-12-18: parked, then safe mode and an upload, so the
       streak is gone; the report is what is left */
    report_of("addon_run");
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT, rt_recovery_decide(0, &s_report, "addon_run", 0));

    uint32_t ack = rt_recovery_identity(&s_report);

    TEST_ASSERT_NOT_EQUAL(0, ack);
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, "addon_run", ack));
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT,
                      rt_recovery_decide(0, &s_report, "addon_run", ack ^ 1U));

    /* another task's crash: not this caller's business */
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, "mesh", 0));
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, "", 0));
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, NULL, 0));
    report_of("addon_run_x");
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, "addon_run", 0));
}

void test_recovery_a_new_crash_holds_again(void)
{
    report_of("addon_run");
    uint32_t ack = rt_recovery_identity(&s_report);

    /* the same crash stored again later, another place, another run, another
       image: each is a report nobody acknowledged */
    s_report.stored_unix += 86400;
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT, rt_recovery_decide(0, &s_report, "addon_run", ack));
    report_of("addon_run");
    s_report.crash.pc += 4;
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT, rt_recovery_decide(0, &s_report, "addon_run", ack));
    report_of("addon_run");
    s_report.crash.sequence++;
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT, rt_recovery_decide(0, &s_report, "addon_run", ack));
    report_of("addon_run");
    strcpy(s_report.firmware, "6.0.0-beta.1902");
    TEST_ASSERT_EQUAL(RT_RECOVERY_REPORT, rt_recovery_decide(0, &s_report, "addon_run", ack));

    /* what is not part of the identity changes nothing */
    report_of("addon_run");
    s_report.streak = 1;
    s_report.parked = false;
    s_report.crash.bt[0] = 0x1234;
    TEST_ASSERT_EQUAL(RT_RECOVERY_NONE, rt_recovery_decide(0, &s_report, "addon_run", ack));
}

void test_recovery_identity_ignores_bytes_past_the_strings(void)
{
    report_of("addon_run");
    uint32_t a = rt_recovery_identity(&s_report);

    /* garbage after the terminator of a stored string, and a string that
       fills its field without one */
    s_report.crash.task[12] = 'Z';
    TEST_ASSERT_EQUAL_UINT32(a, rt_recovery_identity(&s_report));
    memset(s_report.crash.task, 'a', sizeof(s_report.crash.task));
    TEST_ASSERT_NOT_EQUAL(a, rt_recovery_identity(&s_report));
    TEST_ASSERT_NOT_EQUAL(0, rt_recovery_identity(&s_report));
}

void test_recovery_rules_level_from_the_streak_and_the_latch(void)
{
    /* one quick crash: the add-ons only (rt_recovery_decide) */
    TEST_ASSERT_EQUAL(RT_RULES_NONE, rt_recovery_rules_decide(0, RT_HOLD_NONE, false));
    TEST_ASSERT_EQUAL(RT_RULES_NONE, rt_recovery_rules_decide(1, RT_HOLD_NONE, false));
    TEST_ASSERT_FALSE(rt_recovery_must_latch(1, RT_HOLD_NONE));

    /* two: the rules too, and the latch is stored */
    TEST_ASSERT_EQUAL(RT_RULES_STREAK, rt_recovery_rules_decide(2, RT_HOLD_NONE, false));
    TEST_ASSERT_TRUE(rt_recovery_must_latch(2, RT_HOLD_NONE));
    TEST_ASSERT_FALSE(rt_recovery_must_latch(2, RT_HOLD_AUTO));
    TEST_ASSERT_FALSE(rt_recovery_must_latch(3, RT_HOLD_MANUAL));

    /* the park's retry keeps the streak at 3: still level 2 */
    TEST_ASSERT_EQUAL(RT_RULES_STREAK, rt_recovery_rules_decide(3, RT_HOLD_AUTO, false));

    /* a power cycle forgets the streak, not the latch */
    TEST_ASSERT_EQUAL(RT_RULES_LATCHED, rt_recovery_rules_decide(0, RT_HOLD_AUTO, false));
    /* a value this build does not know holds as well */
    TEST_ASSERT_EQUAL(RT_RULES_LATCHED, rt_recovery_rules_decide(0, 0x7F, false));
}

void test_recovery_rules_by_hand_and_by_file(void)
{
    TEST_ASSERT_EQUAL(RT_RULES_MANUAL, rt_recovery_rules_decide(0, RT_HOLD_MANUAL, false));
    TEST_ASSERT_EQUAL(RT_RULES_MANUAL, rt_recovery_rules_decide(2, RT_HOLD_MANUAL, false));
    /* the file names itself first: it is what a user removes */
    TEST_ASSERT_EQUAL(RT_RULES_FILE, rt_recovery_rules_decide(0, RT_HOLD_NONE, true));
    TEST_ASSERT_EQUAL(RT_RULES_FILE, rt_recovery_rules_decide(2, RT_HOLD_MANUAL, true));
    TEST_ASSERT_FALSE(rt_recovery_must_latch(0, RT_HOLD_NONE));
}
