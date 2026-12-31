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
 * @file autopid_ext_core.c
 * @brief The external-value table, the pure part (2026-12-16). See the header.
 */
#include "autopid_ext_core.h"

#include <string.h>

bool ap_ext_live(const ap_ext_slot_t *s, int64_t now_us)
{
    return s->valid && (s->expires_us == 0 || now_us < s->expires_us);
}

const char *ap_ext_name_check(const char *name)
{
    if (name == NULL || name[0] == '\0')
    {
        return "name is empty";
    }

    if (strlen(name) > AP_NAME_LEN - 1)
    {
        return "name is longer than 31 characters";
    }

    for (const char *p = name; *p != '\0'; p++)
    {
        bool ok = (*p >= 'A' && *p <= 'Z') || (*p >= 'a' && *p <= 'z') ||
                  (*p >= '0' && *p <= '9') || *p == '_';

        if (!ok)
        {
            return "name may hold only A-Z, a-z, 0-9 and _";
        }
    }

    return NULL;
}

int64_t ap_ext_ttl_us(uint32_t ttl_s)
{
    if (ttl_s == 0)
    {
        return 0;
    }

    if (ttl_s > AP_EXT_TTL_MAX_S)
    {
        ttl_s = AP_EXT_TTL_MAX_S;
    }

    return (int64_t)ttl_s * 1000000LL;
}

int ap_ext_table_find(const ap_ext_slot_t *t, int n, const char *name,
                      int64_t now_us)
{
    for (int i = 0; i < n; i++)
    {
        if (ap_ext_live(&t[i], now_us) && strcmp(t[i].name, name) == 0)
        {
            return i;
        }
    }

    return -1;
}

static int first_free(const ap_ext_slot_t *t, int n, int64_t now_us)
{
    for (int i = 0; i < n; i++)
    {
        if (!ap_ext_live(&t[i], now_us))
        {
            return i;
        }
    }

    return -1;
}

static int live_scripts(const ap_ext_slot_t *t, int n, int64_t now_us)
{
    int count = 0;

    for (int i = 0; i < n; i++)
    {
        if (ap_ext_live(&t[i], now_us) && t[i].owner == AP_EXT_OWNER_SCRIPT)
        {
            count++;
        }
    }

    return count;
}

int ap_ext_table_put(ap_ext_slot_t *t, int n, int cap, const char *name,
                     const char *unit, double value, uint8_t owner,
                     int64_t ttl_us, int64_t now_us, bool *out_changed)
{
    int slot = ap_ext_table_find(t, n, name, now_us);

    if (slot >= 0 && owner == AP_EXT_OWNER_SCRIPT &&
        t[slot].owner != AP_EXT_OWNER_SCRIPT)
    {
        return AP_EXT_ERR_OWNED;
    }

    if (slot < 0)
    {
        if (owner == AP_EXT_OWNER_SCRIPT &&
            live_scripts(t, n, now_us) >= cap)
        {
            return AP_EXT_ERR_CAP;
        }

        slot = first_free(t, n, now_us);

        if (slot < 0)
        {
            return AP_EXT_ERR_FULL;
        }
    }

    bool was_live = ap_ext_live(&t[slot], now_us);
    bool changed = !(was_live && t[slot].value == value);

    if (!was_live)
    {
        memset(&t[slot], 0, sizeof(t[slot])); /* a new life: no old marks */
    }

    strlcpy(t[slot].name, name, sizeof(t[slot].name));
    strlcpy(t[slot].unit, unit != NULL ? unit : "", sizeof(t[slot].unit));
    t[slot].value = value;
    t[slot].ts_us = now_us;
    t[slot].expires_us = (ttl_us > 0) ? now_us + ttl_us : 0;
    t[slot].owner = owner;
    t[slot].valid = true;

    if (out_changed != NULL)
    {
        *out_changed = changed;
    }

    return slot;
}

int ap_ext_table_clear(ap_ext_slot_t *t, int n, const char *name,
                       int64_t now_us)
{
    int slot = ap_ext_table_find(t, n, name, now_us);

    if (slot < 0)
    {
        return AP_EXT_ERR_NOTFOUND;
    }

    if (t[slot].owner != AP_EXT_OWNER_SCRIPT)
    {
        return AP_EXT_ERR_OWNED;
    }

    memset(&t[slot], 0, sizeof(t[slot]));
    return 0;
}

int ap_ext_table_clear_from(ap_ext_slot_t *t, int n, const char *name,
                            int64_t now_us, const char *from)
{
    int slot = ap_ext_table_find(t, n, name, now_us);

    if (slot < 0)
    {
        return AP_EXT_ERR_NOTFOUND;
    }

    if (t[slot].owner != AP_EXT_OWNER_SCRIPT)
    {
        return AP_EXT_ERR_OWNED;
    }

    const char *have = t[slot].from;
    bool script = (from[0] == '\0' || strcmp(from, "script") == 0);
    bool mine = script ? (have[0] == '\0' || strcmp(have, "script") == 0)
                       : strcmp(have, from) == 0;

    if (!mine)
    {
        return AP_EXT_ERR_OTHER;
    }

    memset(&t[slot], 0, sizeof(t[slot]));
    return 0;
}

int ap_ext_table_drop_if(ap_ext_slot_t *t, int n, int64_t now_us,
                         bool (*pred)(const char *name, void *ctx), void *ctx)
{
    int dropped = 0;

    for (int i = 0; i < n; i++)
    {
        if (ap_ext_live(&t[i], now_us) && t[i].owner == AP_EXT_OWNER_SCRIPT &&
            pred(t[i].name, ctx))
        {
            memset(&t[i], 0, sizeof(t[i]));
            dropped++;
        }
    }

    return dropped;
}

void ap_ext_table_notify(ap_ext_slot_t *s, double value, bool changed,
                         int64_t now_us, int64_t min_event_us,
                         ap_ext_notify_t *out)
{
    out->changed = changed;

    if (s->owner != AP_EXT_OWNER_SCRIPT)
    {
        out->sink = true;
        out->event = changed;
        return;
    }

    out->sink = changed || now_us - s->sink_us >= AP_EXT_SINK_REPEAT_US;
    out->event = !s->evented ||
                 (value != s->event_val && now_us - s->event_us >= min_event_us);

    if (out->sink)
    {
        s->sink_us = now_us;
    }

    if (out->event)
    {
        s->evented = true;
        s->event_us = now_us;
        s->event_val = value;
    }
}
