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
 * @file restart_tracker_recovery_core.c
 * @brief Recovery mode's pure half: whether this start holds back what a
 *        user added (the add-ons), and the identity of a stored crash
 *        report that a user has acknowledged. No IDF dependencies:
 *        compiled as-is by the host unit tests.
 *
 * The rule, whole. A start holds when the run before crashed before it
 * settled (the brake's streak is 1 or more: it lives in RTC memory and
 * survives a warm reset only), or when the stored crash report (NVS: it
 * survives a power cycle, safe mode and a firmware upload) names the task
 * the caller asks about and nobody has acknowledged that report yet. A
 * user acknowledges it (the clear route, the console); a new crash is a
 * new report with another identity, and holds again.
 *
 * Level 2 (2026-12-18), the rules held too: the streak reached
 * RT_RECOVERY_RULES_STREAK (and latches, so that a power cycle does not
 * forget it), a latch from before or from a user, or the composition root's
 * file. A user's clear drops the latch.
 */
#include "restart_tracker_private.h"

#include <string.h>

uint32_t rt_recovery_identity(const restart_tracker_report_t *report)
{
    struct
    {
        int64_t  stored_unix;
        uint32_t sequence;
        uint32_t pc;
        uint32_t uptime_s;
        char     task[sizeof(report->crash.task)];
        char     firmware[sizeof(report->firmware)];
    } key;

    memset(&key, 0, sizeof(key));
    key.stored_unix = report->stored_unix;
    key.sequence = report->crash.sequence;
    key.pc = report->crash.pc;
    key.uptime_s = report->crash.uptime_s;
    /* the strings up to their end: what lies past it is no part of them */
    memcpy(key.task, report->crash.task,
           strnlen(report->crash.task, sizeof(key.task) - 1));
    memcpy(key.firmware, report->firmware,
           strnlen(report->firmware, sizeof(key.firmware) - 1));

    uint32_t id = rt_crc32_bytes((const uint8_t *)&key, sizeof(key));

    return (id != 0U) ? id : 1U; /* 0 is "nothing acknowledged" */
}

rt_recovery_why_t rt_recovery_decide(uint8_t streak,
                                     const restart_tracker_report_t *report,
                                     const char *task, uint32_t ack)
{
    if (streak >= 1U)
    {
        return RT_RECOVERY_STREAK;
    }

    if (report == NULL || task == NULL || task[0] == '\0')
    {
        return RT_RECOVERY_NONE;
    }

    if (strncmp(report->crash.task, task, sizeof(report->crash.task)) != 0)
    {
        return RT_RECOVERY_NONE;
    }

    return (ack == rt_recovery_identity(report)) ? RT_RECOVERY_NONE
                                                 : RT_RECOVERY_REPORT;
}

rt_rules_why_t rt_recovery_rules_decide(uint8_t streak, uint8_t latch,
                                        bool file)
{
    if (file)
    {
        return RT_RULES_FILE;
    }

    if (latch == RT_HOLD_MANUAL)
    {
        return RT_RULES_MANUAL;
    }

    if (streak >= RT_RECOVERY_RULES_STREAK)
    {
        return RT_RULES_STREAK;
    }

    return (latch != RT_HOLD_NONE) ? RT_RULES_LATCHED : RT_RULES_NONE;
}

bool rt_recovery_must_latch(uint8_t streak, uint8_t latch)
{
    return streak >= RT_RECOVERY_RULES_STREAK && latch == RT_HOLD_NONE;
}
