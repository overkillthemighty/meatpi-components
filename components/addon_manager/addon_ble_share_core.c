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
 * @file addon_ble_share_core.c
 * @brief The rules of the shared Bluetooth scan (2026-12-28, v1.1): the
 *        controller scan is the union of the add-ons' subscriptions, an
 *        address once per scan in software, the cap. Pure: addon_ble.c
 *        applies them.
 */
#include <string.h>

#include "addon_ble.h"

void addon_ble_sp_resolve(const addon_ble_sp_t *in, addon_ble_sp_t *out)
{
    *out = *in;

    if (out->interval_ms == 0)
    {
        out->interval_ms = ADDON_BLE_DEF_INTERVAL_MS;
    }

    if (out->window_ms == 0)
    {
        /* the default window, but never past a short interval */
        out->window_ms = (out->interval_ms < ADDON_BLE_DEF_WINDOW_MS)
                         ? out->interval_ms : ADDON_BLE_DEF_WINDOW_MS;
    }
}

/* a's duty (window/interval) is higher than b's: cross-multiplied */
static bool busier(const addon_ble_sp_t *a, const addon_ble_sp_t *b)
{
    uint32_t da = (uint32_t)a->window_ms * b->interval_ms;
    uint32_t db = (uint32_t)b->window_ms * a->interval_ms;

    if (da != db)
    {
        return da > db;
    }

    return a->interval_ms < b->interval_ms;     /* a tie: the shorter interval */
}

bool addon_ble_sp_merge(const addon_ble_sp_t *subs, size_t n,
                        addon_ble_sp_t *out)
{
    if (n == 0)
    {
        return false;
    }

    bool all_dup = true;

    *out = subs[0];

    for (size_t i = 0; i < n; i++)
    {
        if (busier(&subs[i], out))
        {
            out->interval_ms = subs[i].interval_ms;
            out->window_ms = subs[i].window_ms;
        }

        all_dup = all_dup && subs[i].dup_filter;
    }

    out->dup_filter = all_dup;
    return true;
}

bool addon_ble_sp_same(const addon_ble_sp_t *a, const addon_ble_sp_t *b)
{
    return a->interval_ms == b->interval_ms && a->window_ms == b->window_ms &&
           a->dup_filter == b->dup_filter;
}

addon_ble_ctl_t addon_ble_ctl_plan(bool running, const addon_ble_sp_t *cur,
                                   const addon_ble_sp_t *subs, size_t n,
                                   addon_ble_sp_t *want)
{
    if (!addon_ble_sp_merge(subs, n, want))
    {
        return running ? ADDON_BLE_CTL_STOP : ADDON_BLE_CTL_KEEP;
    }

    if (!running)
    {
        return ADDON_BLE_CTL_START;
    }

    return addon_ble_sp_same(want, cur) ? ADDON_BLE_CTL_KEEP
                                        : ADDON_BLE_CTL_RESTART;
}

const char *addon_ble_join_check(unsigned subs, bool already)
{
    _Static_assert(ADDON_BLE_SUBS_MAX == 4, "the cap sentence says 4");

    if (already)
    {
        return "this add-on is scanning already";
    }

    if (subs >= ADDON_BLE_SUBS_MAX)
    {
        return "4 add-ons are scanning already: the most that can share the scan";
    }

    return NULL;
}

bool addon_ble_sw_dup(bool sub_dup, bool controller_dup)
{
    return sub_dup && !controller_dup;
}

void addon_seen_reset(addon_seen_t *s)
{
    uint32_t epoch = s->epoch;

    memset(s, 0, sizeof(*s));
    s->epoch = epoch;
}

bool addon_seen_epoch(addon_seen_t *s, uint32_t epoch)
{
    if (s->epoch == epoch)
    {
        return false;
    }

    addon_seen_reset(s);
    s->epoch = epoch;
    return true;
}

addon_ble_fail_t addon_ble_join_failed(bool was_running, bool put_back_ok)
{
    if (!was_running)
    {
        return ADDON_BLE_FAIL_NOTHING;
    }

    return put_back_ok ? ADDON_BLE_FAIL_PUT_BACK : ADDON_BLE_FAIL_END_ALL;
}

bool addon_seen_add(addon_seen_t *s, const uint8_t addr[6], uint8_t addr_type)
{
    for (uint8_t i = 0; i < s->n; i++)
    {
        if (memcmp(s->key[i], addr, 6) == 0 && s->key[i][6] == addr_type)
        {
            return false;
        }
    }

    uint8_t at = s->n;

    if (s->n < ADDON_BLE_SEEN)
    {
        s->n++;
    }
    else
    {
        at = s->next;       /* full: the oldest goes, so a very busy
                               neighbourhood repeats, it is not cut off */
        s->next = (uint8_t)((s->next + 1) % ADDON_BLE_SEEN);
    }

    memcpy(s->key[at], addr, 6);
    s->key[at][6] = addr_type;
    return true;
}
