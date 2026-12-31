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
 * @file addon_core.c
 * @brief PURE: the PSRAM meter, the CPU window, the crash limit, the
 *        event-key pool and the names of states and reasons. Host-tested.
 */
#include "addon_manager_private.h"

#include <string.h>

/* ---- PSRAM meter -------------------------------------------------------- */

bool addon_mem_admit(addon_mem_t *m, size_t more)
{
    if (!m->enforce || m->used + more <= m->cap)
    {
        return true;
    }

    m->refused++;
    return false;
}

void addon_mem_account(addon_mem_t *m, size_t freed, size_t taken)
{
    /* never below 0: a block freed that the meter never saw (one taken
       before the add-on was charged) must not wrap the count */
    m->used = (freed > m->used) ? 0 : m->used - freed;
    m->used += taken;

    if (m->used > m->peak)
    {
        m->peak = m->used;
    }
}

/* ---- CPU ----------------------------------------------------------------- */

addon_cpu_limits_t addon_cpu_limits(addon_cpu_class_t cls)
{
    addon_cpu_limits_t low = { 50, 50 };
    addon_cpu_limits_t normal = { ADDON_CALL_LIMIT_MAX_MS, 200 };

    return (cls == ADDON_CPU_NORMAL) ? normal : low;
}

static uint16_t permille(uint64_t busy_us, int64_t span_ms)
{
    if (span_ms <= 0)
    {
        return 0;
    }

    uint64_t pm = busy_us / (uint64_t)span_ms; /* us per ms = permille */

    return (pm > 1000) ? 1000 : (uint16_t)pm;
}

bool addon_cpu_charge(addon_cpu_t *c, int64_t now_ms, uint32_t busy_us,
                      uint16_t limit_permille)
{
    if (c->window_ms == 0)
    {
        c->window_ms = now_ms;
    }
    else if (now_ms - c->window_ms >= ADDON_CPU_WINDOW_MS)
    {
        /* the window ended: keep its duty, start one at now */
        c->last_permille = permille(c->busy_us, ADDON_CPU_WINDOW_MS);
        c->had_window = true;
        c->window_ms = now_ms;
        c->busy_us = 0;
    }

    c->busy_us += busy_us;

    /* over the budget as soon as the window's busy time passes it, not
       when the window ends */
    return c->busy_us > (uint64_t)limit_permille * ADDON_CPU_WINDOW_MS;
}

uint32_t addon_cpu_busy(int64_t wall_us, int64_t io_us, int64_t waits_us,
                        int64_t run_us)
{
    int64_t busy = wall_us - io_us;

    /* a blocked task's run time stops, so the waits past the credit are
       added back: only time other tasks had the processor is left out */
    int64_t own = run_us + ((waits_us > io_us) ? waits_us - io_us : 0);

    if (run_us >= 0 && own < busy)
    {
        busy = own;
    }

    if (busy < 0)
    {
        return 0;
    }

    return (busy > (int64_t)UINT32_MAX) ? UINT32_MAX : (uint32_t)busy;
}

int64_t addon_deadline_more(int64_t limit_us, int64_t wall_us, int64_t io_us,
                            int64_t used_us, int64_t grace_us)
{
    int64_t cap = limit_us + io_us + grace_us;

    if (used_us >= limit_us || wall_us >= cap)
    {
        return 0;
    }

    int64_t more = limit_us - used_us;

    return (wall_us + more > cap) ? cap - wall_us : more;
}

uint16_t addon_cpu_duty(const addon_cpu_t *c, int64_t now_ms)
{
    if (c->window_ms == 0)
    {
        return 0;
    }

    int64_t span = now_ms - c->window_ms;

    if (span >= ADDON_CPU_WINDOW_MS)
    {
        /* the current window is over without a charge to close it */
        return permille(c->busy_us, span);
    }

    if (c->had_window)
    {
        return c->last_permille;
    }

    return permille(c->busy_us, (span > 0) ? span : 1);
}

/* ---- crash limit ------------------------------------------------------- */

bool addon_crash_record(addon_crashes_t *c, int64_t now_ms)
{
    if (c->total < UINT16_MAX)
    {
        c->total++;
    }

    if (c->n == ADDON_CRASH_LIMIT)
    {
        memmove(&c->at_ms[0], &c->at_ms[1],
                sizeof(c->at_ms[0]) * (ADDON_CRASH_LIMIT - 1));
        c->n--;
    }

    c->at_ms[c->n++] = now_ms;

    return c->n == ADDON_CRASH_LIMIT &&
           now_ms - c->at_ms[0] <= ADDON_CRASH_WINDOW_MS;
}

/* ---- event keys and names ---------------------------------------------- */

static bool word_ok(const char *s, bool dots)
{
    size_t n = 0;

    for (; s != NULL && s[n] != '\0'; n++)
    {
        char c = s[n];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              (dots && c == '.')))
        {
            return false;
        }
    }

    return n >= 1 && n < ADDON_KEY_LEN;
}

const char *addon_key_intern(addon_keys_t *pool, const char *key,
                             uint8_t owner)
{
    if (!word_ok(key, false))
    {
        return NULL;
    }

    for (size_t i = 0; i < pool->n; i++)
    {
        if (strcmp(pool->key[i], key) == 0)
        {
            return pool->key[i];
        }
    }

    size_t mine = 0;

    for (size_t i = 0; i < pool->n; i++)
    {
        mine += (pool->owner[i] == owner) ? 1 : 0;
    }

    if (pool->n >= ADDON_KEYS_MAX || mine >= ADDON_KEYS_PER_ADDON)
    {
        return NULL;
    }

    strcpy(pool->key[pool->n], key); /* length checked by word_ok */
    pool->owner[pool->n] = owner;
    return pool->key[pool->n++];
}

bool addon_rate_take(addon_rate_t *r, int64_t now_ms)
{
    const uint32_t full = ADDON_EMIT_BURST * 1000;

    if (r->last_ms == 0)
    {
        r->milli_tokens = full;
    }
    else if (now_ms > r->last_ms)
    {
        uint64_t add = (uint64_t)(now_ms - r->last_ms) * ADDON_EMIT_PER_S;

        r->milli_tokens = (add >= full - r->milli_tokens)
                          ? full : r->milli_tokens + (uint32_t)add;
    }

    r->last_ms = (now_ms > 0) ? now_ms : 1;

    if (r->milli_tokens < 1000)
    {
        return false;
    }

    r->milli_tokens -= 1000;
    return true;
}

bool addon_event_name_ok(const char *name)
{
    return word_ok(name, true);
}

const char *addon_state_name(addon_state_t st)
{
    static const char *const NAMES[] =
    {
        [ADDON_STATE_INVALID]  = "invalid",
        [ADDON_STATE_LOADED]   = "loaded",
        [ADDON_STATE_RUNNING]  = "running",
        [ADDON_STATE_STOPPED]  = "stopped",
        [ADDON_STATE_CRASHED]  = "crashed",
        [ADDON_STATE_DISABLED] = "disabled",
        [ADDON_STATE_SKIPPED]  = "skipped",
        [ADDON_STATE_REMOVED]  = "removed",
        [ADDON_STATE_ENABLED]  = "enabled",    /* 2026-12-24 */
    };

    return ((size_t)st < sizeof(NAMES) / sizeof(NAMES[0])) ? NAMES[st] : "?";
}

const char *addon_reason_name(addon_reason_t why)
{
    static const char *const NAMES[] =
    {
        [ADDON_REASON_NONE]      = "",
        [ADDON_REASON_MANIFEST]  = "manifest",
        [ADDON_REASON_LOAD]      = "load",
        [ADDON_REASON_EXCEPTION] = "exception",
        [ADDON_REASON_TIMEOUT]   = "timeout",
        [ADDON_REASON_CPU]       = "cpu",
        [ADDON_REASON_OOM]       = "oom",
        [ADDON_REASON_SLEEP]     = "sleep",
        [ADDON_REASON_RECOVERY]  = "recovery",
        [ADDON_REASON_NO_PSRAM]  = "no_psram",
    };

    return ((size_t)why < sizeof(NAMES) / sizeof(NAMES[0])) ? NAMES[why] : "?";
}

const char *addon_cpu_class_name(addon_cpu_class_t cls)
{
    return (cls == ADDON_CPU_NORMAL) ? "normal" : "low";
}
