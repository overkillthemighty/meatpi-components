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
 * @file addon_ble_core.c
 * @brief PURE (2026-12-28): the scan filter, the table the host task puts
 *        reports in, and the delivery rate. No IDF, no locks (the caller
 *        brackets the table). Host-tested.
 */
#include "addon_ble.h"

#include <stdio.h>
#include <string.h>

void addon_ble_filter_init(addon_ble_filter_t *f)
{
    memset(f, 0, sizeof(*f));
    f->mfg = -1;
}

static bool has_uuid(const addon_ad_t *ad, const addon_uuid_t *u)
{
    for (uint8_t i = 0; i < ad->n_uuids; i++)
    {
        if (memcmp(ad->uuid[i].b, u->b, 16) == 0)
        {
            return true;
        }
    }

    for (uint8_t i = 0; i < ad->n_svc; i++)
    {
        if (memcmp(ad->svc[i].uuid.b, u->b, 16) == 0)
        {
            return true;
        }
    }

    return false;
}

bool addon_ble_match(const addon_ble_filter_t *f, const addon_ad_t *ad,
                     const uint8_t *raw, int8_t rssi)
{
    if (f->has_rssi && rssi < f->rssi_min)
    {
        return false;
    }

    if (f->mfg >= 0)
    {
        if (!ad->has_mfg ||
            (uint32_t)(raw[ad->mfg_off] | (raw[ad->mfg_off + 1] << 8)) !=
            (uint32_t)f->mfg)
        {
            return false;
        }
    }

    if (f->prefix_len > 0 &&
        (!ad->has_name || ad->name_len < f->prefix_len ||
         memcmp(raw + ad->name_off, f->prefix, f->prefix_len) != 0))
    {
        return false;
    }

    if (f->n_uuids > 0)
    {
        bool any = false;

        for (uint8_t i = 0; i < f->n_uuids && !any; i++)
        {
            any = has_uuid(ad, &f->uuid[i]);
        }

        if (!any)
        {
            return false;
        }
    }

    return true;
}

/* ---- the table -------------------------------------------------------------- */

void addon_bq_reset(addon_bq_t *q)
{
    memset(q->used, 0, sizeof(q->used));
    q->next_seq = 0;
}

addon_bq_put_t addon_bq_put(addon_bq_t *q, const addon_ble_rep_t *r)
{
    int free_at = -1;

    for (int i = 0; i < ADDON_BQ_SLOTS; i++)
    {
        if (!q->used[i])
        {
            if (free_at < 0)
            {
                free_at = i;
            }
        }
        else if (q->rep[i].addr_type == r->addr_type &&
                 memcmp(q->rep[i].addr, r->addr, 6) == 0)
        {
            q->rep[i] = *r;             /* its place in the order stays */
            return ADDON_BQ_REPLACED;
        }
    }

    if (free_at < 0)
    {
        return ADDON_BQ_FULL;
    }

    q->rep[free_at] = *r;
    q->seq[free_at] = q->next_seq++;
    q->used[free_at] = true;
    return ADDON_BQ_NEW;
}

bool addon_bq_take(addon_bq_t *q, addon_ble_rep_t *out)
{
    int at = -1;

    /* the oldest: the one furthest behind next_seq, the largest distance
       (a wrap of the count is fine) */
    for (int i = 0; i < ADDON_BQ_SLOTS; i++)
    {
        if (q->used[i] &&
            (at < 0 || (uint32_t)(q->next_seq - q->seq[i]) >
                       (uint32_t)(q->next_seq - q->seq[at])))
        {
            at = i;
        }
    }

    if (at < 0)
    {
        return false;
    }

    *out = q->rep[at];
    q->used[at] = false;
    return true;
}

bool addon_bq_pending(const addon_bq_t *q)
{
    for (int i = 0; i < ADDON_BQ_SLOTS; i++)
    {
        if (q->used[i])
        {
            return true;
        }
    }

    return false;
}

/* ---- the rates ----------------------------------------------------------------- */

static unsigned clamp_rate(unsigned per_s)
{
    return per_s < 1 ? 1 : per_s > ADDON_BLE_RATE_MAX ? ADDON_BLE_RATE_MAX
                                                      : per_s;
}

/* the tokens (x 1000) at @p now_ms. The bucket holds one token and starts
   with it: refilling at per_s a second it gives at most per_s deliveries
   in any window of a second */
static uint32_t tokens_at(const addon_brate_t *r, int64_t now_ms,
                          unsigned per_s)
{
    const uint32_t full = 1000u;

    if (r->last_ms == 0)
    {
        return full;
    }

    if (now_ms <= r->last_ms)
    {
        return r->milli_tokens;
    }

    uint64_t add = (uint64_t)(now_ms - r->last_ms) * per_s;

    return (add >= full - r->milli_tokens) ? full
                                           : r->milli_tokens + (uint32_t)add;
}

bool addon_brate_take(addon_brate_t *r, int64_t now_ms, unsigned per_s)
{
    per_s = clamp_rate(per_s);

    uint32_t t = tokens_at(r, now_ms, per_s);

    r->last_ms = (now_ms > 0) ? now_ms : 1;
    r->milli_tokens = t;

    if (t < 1000)
    {
        return false;
    }

    r->milli_tokens = t - 1000;
    return true;
}

uint32_t addon_brate_wait_ms(const addon_brate_t *r, int64_t now_ms,
                             unsigned per_s)
{
    per_s = clamp_rate(per_s);

    uint32_t t = tokens_at(r, now_ms, per_s);

    return (t >= 1000) ? 0 : (1000u - t + per_s - 1) / per_s;
}

uint32_t addon_ble_state_wait_ms(int64_t last_ms, int64_t now_ms)
{
    if (last_ms == 0 || now_ms >= last_ms + ADDON_BLE_STATE_GAP_MS)
    {
        return 0;
    }

    return (uint32_t)(last_ms + ADDON_BLE_STATE_GAP_MS - now_ms);
}

/* ---- the options of ble.scan ------------------------------------------------- */

typedef struct
{
    const char *key;
    int32_t lo, hi;
} int_opt_t;

static const int_opt_t INT_OPTS[] =
{
    { "interval_ms", 20, 10240 },
    { "window_ms", 3, 10240 },
    { "mfg", 0, 0xFFFF },
    { "rssi_min", -127, 20 },
    { "max_rate", 1, ADDON_BLE_RATE_MAX },
};

void addon_ble_opt_type_msg(char *out, size_t n, const char *key,
                            addon_bo_kind_t kind)
{
    static const char *const WHAT[] =
    {
        [ADDON_BO_INT] = "an integer",
        [ADDON_BO_BOOL] = "true or false",
        [ADDON_BO_LIST] = "a list of texts",
        [ADDON_BO_TEXT] = "a text",
    };

    snprintf(out, n, "ble.scan: %s must be %s", key, WHAT[kind]);
}

bool addon_ble_opt_int_ok(const char *key, int64_t v, char *err, size_t n)
{
    for (size_t i = 0; i < sizeof(INT_OPTS) / sizeof(INT_OPTS[0]); i++)
    {
        if (strcmp(key, INT_OPTS[i].key) == 0 &&
            (v < INT_OPTS[i].lo || v > INT_OPTS[i].hi))
        {
            snprintf(err, n, "ble.scan: %s must be %d..%d", key,
                     (int)INT_OPTS[i].lo, (int)INT_OPTS[i].hi);
            return false;
        }
    }

    return true;
}

bool addon_ble_opt_window_ok(uint16_t interval_ms, uint16_t window_ms,
                             char *err, size_t n)
{
    if (window_ms > (interval_ms != 0 ? interval_ms
                                      : 100))
    {
        snprintf(err, n, "ble.scan: window_ms is longer than interval_ms");
        return false;
    }

    return true;
}

bool addon_ble_opt_count_ok(const char *key, size_t count, char *err, size_t n)
{
    if (strcmp(key, "uuids") == 0 && count > ADDON_BLE_F_UUIDS)
    {
        snprintf(err, n, "ble.scan: uuids holds 4 at most");
        return false;
    }

    if (strcmp(key, "name_prefix") == 0 && count > ADDON_BLE_PREFIX)
    {
        snprintf(err, n, "ble.scan: name_prefix holds 15 characters at most");
        return false;
    }

    return true;
}

int addon_ble_refused_text(char *out, size_t n, const char *why)
{
    return snprintf(out, n, "ble.scan refused: %s", why);
}

void addon_ble_opt_uuid_msg(char *out, size_t n)
{
    snprintf(out, n, "ble.scan: uuids holds a text that is not a UUID");
}

bool addon_ble_scan_alive(bool on, const char *cur_owner, const char *name)
{
    return on && cur_owner != NULL && name != NULL &&
           strcmp(cur_owner, name) == 0;
}

