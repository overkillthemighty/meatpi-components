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
 * @file addon_disable_core.c
 * @brief PURE (2026-12-24): the rules of disabling an add-on that need no
 *        device: the crash streak behind `auto_disable_crashes`, the text
 *        of the flag file, what a POST disable or enable does and answers,
 *        and the security log's detail. Host-tested.
 */
#include "addon_disable.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

bool addon_streak_crash(addon_streak_t *st, int64_t now_ms, int limit)
{
    if (st->n > 0 && now_ms - st->last_ms >= ADDON_STREAK_RESET_MS)
    {
        st->n = 0;
    }

    if (st->n < UINT8_MAX)
    {
        st->n++;
    }

    st->last_ms = now_ms;
    return limit > 0 && st->n >= limit;
}

addon_crash_verdict_t addon_crash_judge(addon_crashes_t *c, addon_streak_t *st,
                                        int64_t now_ms, int limit)
{
    bool old_limit = addon_crash_record(c, now_ms);   /* counts the total */

    if (addon_streak_crash(st, now_ms, limit))
    {
        return ADDON_CRASH_DISABLE;
    }

    return (limit == 0 && old_limit) ? ADDON_CRASH_STOP_UNTIL_BOOT
                                     : ADDON_CRASH_RESTART;
}

const char *addon_off_by_name(addon_off_by_t by)
{
    switch (by)
    {
        case ADDON_OFF_USER:    return "user";
        case ADDON_OFF_CRASHES: return "crashes";
        case ADDON_OFF_RESTART: return "restart";
        default:                return "";
    }
}

addon_reason_t addon_reason_from_name(const char *name)
{
    for (int r = ADDON_REASON_NONE + 1; r <= ADDON_REASON_NO_PSRAM; r++)
    {
        if (strcmp(addon_reason_name((addon_reason_t)r), name) == 0)
        {
            return (addon_reason_t)r;
        }
    }

    return ADDON_REASON_NONE;
}

/* 2026-12-30: a start refused for want of free PSRAM never ran the add-on's
   code: it is retried like a crash but does not add to auto_disable_crashes */
bool addon_reason_is_crash(addon_reason_t why)
{
    return why != ADDON_REASON_NO_PSRAM;
}

size_t addon_flag_format(const addon_flag_t *f, char *buf, size_t cap)
{
    char detail[ADDON_DETAIL_LEN];
    size_t i = 0;

    for (; i + 1 < sizeof(detail) && f->detail[i] != '\0'; i++)
    {
        unsigned char c = (unsigned char)f->detail[i];

        detail[i] = (c < 0x20) ? ' ' : (char)c;
    }

    detail[i] = '\0';

    int w = snprintf(buf, cap, "by=%s\ncrashes=%u\nstreak=%u\nreason=%s\ndetail=%s\n",
                     addon_off_by_name(f->by), (unsigned)f->crashes,
                     (unsigned)f->streak,
                     addon_reason_name(f->reason), detail);

    return (w > 0 && (size_t)w < cap) ? (size_t)w : 0;
}

void addon_flag_parse(const char *text, size_t len, addon_flag_t *out)
{
    size_t pos = 0;
    bool have_streak = false;

    memset(out, 0, sizeof(*out));
    out->by = ADDON_OFF_USER;

    while (pos < len)
    {
        const char *line = text + pos;
        size_t n = 0;

        while (pos + n < len && line[n] != '\n')
        {
            n++;
        }

        pos += n + 1;

        if (n > 0 && line[n - 1] == '\r')
        {
            n--;
        }

        char val[ADDON_DETAIL_LEN];
        const char *eq = memchr(line, '=', n);
        size_t vn = (eq != NULL) ? n - (size_t)(eq - line) - 1 : 0;

        if (eq == NULL || vn >= sizeof(val))
        {
            continue;
        }

        memcpy(val, eq + 1, vn);
        val[vn] = '\0';

        size_t kn = (size_t)(eq - line);

        if (kn == 2 && strncmp(line, "by", 2) == 0)
        {
            out->by = (strcmp(val, "crashes") == 0) ? ADDON_OFF_CRASHES
                                                    : ADDON_OFF_USER;
        }
        else if (kn == 7 && strncmp(line, "crashes", 7) == 0)
        {
            unsigned long c = strtoul(val, NULL, 10);

            out->crashes = (c > UINT16_MAX) ? UINT16_MAX : (uint16_t)c;
        }
        else if (kn == 6 && strncmp(line, "streak", 6) == 0)
        {
            unsigned long k = strtoul(val, NULL, 10);

            out->streak = (k > UINT8_MAX) ? UINT8_MAX : (uint8_t)k;
            have_streak = true;
        }
        else if (kn == 6 && strncmp(line, "reason", 6) == 0)
        {
            out->reason = addon_reason_from_name(val);
        }
        else if (kn == 6 && strncmp(line, "detail", 6) == 0)
        {
            memcpy(out->detail, val, vn + 1);
        }
    }

    /* a flag of the first version (no streak line) held the streak in
       `crashes` (2026-12-24) */
    if (!have_streak && out->by == ADDON_OFF_CRASHES)
    {
        out->streak = (out->crashes > UINT8_MAX) ? UINT8_MAX
                                                 : (uint8_t)out->crashes;
    }
}

/* ---- POST /api/addons/<id>/disable and /enable ------------------------ */

static addon_op_plan_t refuse(int status, const char *why)
{
    addon_op_plan_t p = { .status = status, .error = why };

    return p;
}

addon_op_plan_t addon_op_plan(addon_op_t op, bool found, addon_state_t st,
                              bool saved, bool busy, bool going_off)
{
    addon_op_plan_t p = { .status = 200 };

    if (!found)
    {
        return refuse(404, ADDON_ERR_NO_ADDON);
    }

    if (st == ADDON_STATE_REMOVED)
    {
        return refuse(409, ADDON_ERR_REMOVED);
    }

    if (busy)
    {
        return refuse(409, ADDON_ERR_BUSY);
    }

    if (op == ADDON_OP_DISABLE)
    {
        if (st == ADDON_STATE_INVALID)
        {
            return refuse(409, ADDON_ERR_REFUSED);
        }

        /* a disabled one with its flag written has nothing to do; one the
           engine stopped until the next boot is made a lasting one */
        p.persist = !(st == ADDON_STATE_DISABLED && saved);
        p.stop = (st == ADDON_STATE_RUNNING || st == ADDON_STATE_CRASHED);
        return p;
    }

    if (going_off)
    {
        return refuse(409, ADDON_ERR_GOING_OFF);
    }

    p.persist = (st == ADDON_STATE_DISABLED || saved);
    p.restart_needed = (p.persist || st == ADDON_STATE_ENABLED);
    return p;
}

size_t addon_op_json(char *buf, size_t cap, const char *id,
                     addon_state_t st, int restart)
{
    int w = snprintf(buf, cap, "{\"id\":\"%s\",\"state\":\"%s\"", id,
                     addon_state_name(st));

    if (w > 0 && (size_t)w < cap && (restart == 0 || restart == 1))
    {
        w += snprintf(buf + w, cap - (size_t)w, ",\"restart_needed\":%s",
                      restart ? "true" : "false");
    }

    if (w > 0 && (size_t)w < cap)
    {
        w += snprintf(buf + w, cap - (size_t)w, "}");
    }

    return (w > 0 && (size_t)w < cap) ? (size_t)w : 0;
}

size_t addon_state_detail(char *buf, size_t cap, const char *id,
                          addon_audit_t what)
{
    static const char *const WORDS[] =
    {
        [ADDON_AUDIT_DISABLED] = "disabled",
        [ADDON_AUDIT_ENABLED] = "enabled",
        [ADDON_AUDIT_AUTO_DISABLED] = "auto_disabled",
        [ADDON_AUDIT_UNINSTALLED] = "uninstalled",
        [ADDON_AUDIT_PARTLY_REMOVED] = "partly removed",
        [ADDON_AUDIT_DISABLE_UNSAVED] = "disable unsaved",
        [ADDON_AUDIT_AUTO_UNSAVED] = "auto unsaved",
        [ADDON_AUDIT_RESTARTED] = "restarted",
        [ADDON_AUDIT_RESTART_FAILED] = "restart failed",
    };
    int w = snprintf(buf, cap, "%s %s", id, WORDS[what]);

    if (w < 0)
    {
        return 0;
    }

    return ((size_t)w < cap) ? (size_t)w : cap - 1;
}
