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
 * @file addon_timer.c
 * @brief PURE: the add-ons' timers in one sorted array (no FreeRTOS or
 *        esp_timer timer per add-on). Host-tested.
 */
#include "addon_manager_private.h"

#include <string.h>

void addon_timers_init(addon_timers_t *w)
{
    memset(w, 0, sizeof(*w));
}

/* after every timer due at or before @p due: equal times keep their order */
static void insert(addon_timers_t *w, const addon_timer_t *t)
{
    size_t at = w->n;

    while (at > 0 && w->t[at - 1].due_ms > t->due_ms)
    {
        w->t[at] = w->t[at - 1];
        at--;
    }

    w->t[at] = *t;
    w->n++;
}

static void remove_at(addon_timers_t *w, size_t i)
{
    memmove(&w->t[i], &w->t[i + 1], sizeof(w->t[0]) * (w->n - i - 1));
    w->n--;
}

static bool id_in_use(const addon_timers_t *w, uint32_t id)
{
    for (size_t i = 0; i < w->n; i++)
    {
        if (w->t[i].id == id)
        {
            return true;
        }
    }

    return false;
}

size_t addon_timers_count_slot(const addon_timers_t *w, uint8_t slot)
{
    size_t n = 0;

    for (size_t i = 0; i < w->n; i++)
    {
        n += (w->t[i].slot == slot) ? 1 : 0;
    }

    return n;
}

uint32_t addon_timers_add(addon_timers_t *w, uint8_t slot, int64_t due_ms,
                          uint32_t period_ms)
{
    if (w->n >= ADDON_TIMERS_MAX ||
        addon_timers_count_slot(w, slot) >= ADDON_TIMERS_PER_ADDON)
    {
        return 0;
    }

    /* ids grow; after a wrap one still in use is passed over */
    do
    {
        w->last_id++;
    } while (w->last_id == 0 || id_in_use(w, w->last_id));

    addon_timer_t t = { w->last_id, slot, due_ms, period_ms };

    insert(w, &t);
    return t.id;
}

bool addon_timers_cancel(addon_timers_t *w, uint8_t slot, uint32_t id)
{
    for (size_t i = 0; i < w->n; i++)
    {
        if (w->t[i].id == id && w->t[i].slot == slot)
        {
            remove_at(w, i);
            return true;
        }
    }

    return false;
}

size_t addon_timers_cancel_slot(addon_timers_t *w, uint8_t slot)
{
    size_t gone = 0;

    for (size_t i = w->n; i > 0; i--)
    {
        if (w->t[i - 1].slot == slot)
        {
            remove_at(w, i - 1);
            gone++;
        }
    }

    return gone;
}

bool addon_timers_next(const addon_timers_t *w, int64_t *due_ms)
{
    if (w->n == 0)
    {
        return false;
    }

    *due_ms = w->t[0].due_ms;
    return true;
}

bool addon_timers_pop_due(addon_timers_t *w, int64_t now_ms,
                          addon_timer_t *out)
{
    if (w->n == 0 || w->t[0].due_ms > now_ms)
    {
        return false;
    }

    *out = w->t[0];
    remove_at(w, 0);

    if (out->period_ms > 0)
    {
        addon_timer_t next = *out;

        next.due_ms += out->period_ms;

        if (next.due_ms <= now_ms)
        {
            next.due_ms = now_ms + out->period_ms; /* no catch-up burst */
        }

        insert(w, &next);
    }

    return true;
}
