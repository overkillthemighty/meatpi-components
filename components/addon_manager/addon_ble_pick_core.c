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
 * @file addon_ble_pick_core.c
 * @brief PURE (2026-12-31, the Bluetooth device picker): the value of a
 *        ble_device setting, the ble.connect:picked match, the results table,
 *        the filter, the picker's time limits and the JSON of its answers.
 *        Host-tested; the state and the scan are addon_ble_pick.c.
 */
#include "addon_ble_pick.h"
#include "addon_ble_conn.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

/* ---- the value of a ble_device setting ----------------------------------------- */

bool addon_pick_value_ok(const char *v)
{
    uint8_t addr[6];
    int type;

    if (v == NULL)
    {
        return false;
    }

    return v[0] == '\0' || addon_conn_addr_parse(v, addr, &type);
}

bool addon_pick_value_parse(const char *v, uint8_t addr[6], int *atype)
{
    int type;

    if (v == NULL || v[0] == '\0')
    {
        return false;
    }

    return addon_conn_addr_parse(v, addr, (atype != NULL) ? atype : &type);
}

bool addon_pick_allowed(const uint8_t addr[6], const char *const *vals, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        uint8_t a[6];
        int type;

        if (addon_pick_value_parse(vals[i], a, &type) && memcmp(a, addr, 6) == 0)
        {
            return true;
        }
    }

    return false;
}

void addon_pick_addr_text(char *out, size_t n, const uint8_t addr[6])
{
    snprintf(out, n, "%02x:%02x:%02x:%02x:%02x:%02x", addr[0], addr[1], addr[2],
             addr[3], addr[4], addr[5]);
}

int addon_pick_find(const addon_hooks_t *h, const char *key)
{
    for (uint8_t i = 0; i < h->n_pick; i++)
    {
        if (h->setting[h->pick[i].setting].type == ADDON_SET_BLE_DEVICE &&
            strcmp(h->setting[h->pick[i].setting].key, key) == 0)
        {
            return i;
        }
    }

    return -1;
}

void addon_pick_msg_not_device(char *out, size_t n, const char *key, const char *id)
{
    snprintf(out, n, "%s is not a ble_device setting of %s", key, id);
}

/* ---- the results table ------------------------------------------------------------ */

void addon_pick_table_reset(addon_pick_table_t *t)
{
    memset(t, 0, sizeof(*t));
}

static void put_name(addon_pick_dev_t *d, const char *name, size_t len)
{
    if (name == NULL || len == 0)
    {
        return;                         /* a name is kept once seen */
    }

    if (len > ADDON_PICK_NAME_MAX)
    {
        len = ADDON_PICK_NAME_MAX;
    }

    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char)name[i];

        d->name[i] = (c >= 0x20 && c < 0x7f) ? (char)c : '?';
    }

    d->name[len] = '\0';
}

addon_pick_put_t addon_pick_table_put(addon_pick_table_t *t, const uint8_t addr[6],
                                      uint8_t addr_type, int8_t rssi,
                                      const char *name, size_t name_len)
{
    uint8_t weakest = 0;

    for (uint8_t i = 0; i < t->n; i++)
    {
        addon_pick_dev_t *d = &t->dev[i];

        if (d->addr_type == addr_type && memcmp(d->addr, addr, 6) == 0)
        {
            if (rssi > d->rssi)
            {
                d->rssi = rssi;
            }

            put_name(d, name, name_len);
            return ADDON_PICK_PUT_UPDATED;
        }

        if (d->rssi < t->dev[weakest].rssi)
        {
            weakest = i;
        }
    }

    addon_pick_put_t how = ADDON_PICK_PUT_ADDED;
    uint8_t at = t->n;

    if (t->n >= ADDON_PICK_DEVICES)
    {
        if (rssi <= t->dev[weakest].rssi)
        {
            return ADDON_PICK_PUT_DROPPED;
        }

        at = weakest;
        how = ADDON_PICK_PUT_REPLACED;
    }
    else
    {
        t->n++;
    }

    memset(&t->dev[at], 0, sizeof(t->dev[at]));
    memcpy(t->dev[at].addr, addr, 6);
    t->dev[at].addr_type = addr_type;
    t->dev[at].rssi = rssi;
    put_name(&t->dev[at], name, name_len);
    return how;
}

size_t addon_pick_table_order(const addon_pick_table_t *t, uint8_t *order)
{
    /* an insertion sort of at most 20: stable, so a tie keeps its place */
    for (uint8_t i = 0; i < t->n; i++)
    {
        uint8_t k = i;

        while (k > 0 && t->dev[order[k - 1]].rssi < t->dev[i].rssi)
        {
            order[k] = order[k - 1];
            k--;
        }

        order[k] = i;
    }

    return t->n;
}

/* ---- the filter --------------------------------------------------------------------- */

static char lower(char c)
{
    return (c >= 'A' && c <= 'Z') ? (char)(c - 'A' + 'a') : c;
}

bool addon_pick_match(const addon_pick_decl_t *f, const addon_ad_t *ad,
                      const uint8_t *raw)
{
    if (f->prefix_len > 0)
    {
        if (!ad->has_name || ad->name_len < f->prefix_len)
        {
            return false;
        }

        for (uint8_t i = 0; i < f->prefix_len; i++)
        {
            if (lower((char)raw[ad->name_off + i]) != lower(f->prefix[i]))
            {
                return false;
            }
        }
    }

    if (f->n_uuids > 0)
    {
        addon_ble_filter_t bf;

        addon_ble_filter_init(&bf);
        bf.n_uuids = f->n_uuids;

        for (uint8_t i = 0; i < f->n_uuids && i < ADDON_BLE_F_UUIDS; i++)
        {
            memcpy(bf.uuid[i].b, f->uuid[i], 16);
        }

        return addon_ble_match(&bf, ad, raw, 0);
    }

    return true;
}

void addon_pick_scan_params(addon_ble_sp_t *out)
{
    addon_ble_sp_t req = { ADDON_PICK_SCAN_MS, ADDON_PICK_SCAN_MS, false };

    addon_ble_sp_resolve(&req, out);
}

/* ---- a POST's request --------------------------------------------------------------- */

addon_pick_fate_t addon_pick_req_fate(uint32_t seq, uint32_t latest_seq,
                                      uint32_t abandoned_seq)
{
    if (abandoned_seq == seq)
    {
        return ADDON_PICK_REQ_ABANDONED;
    }

    return (latest_seq != seq) ? ADDON_PICK_REQ_REPLACED : ADDON_PICK_REQ_LIVE;
}

bool addon_pick_req_takeable(bool pending, uint32_t seq, uint32_t abandoned_seq)
{
    return pending && abandoned_seq != seq;
}

/* ---- time ------------------------------------------------------------------------------ */

addon_pick_end_t addon_pick_ended(int64_t now_ms, int64_t deadline_ms,
                                  int64_t last_poll_ms)
{
    if (now_ms >= deadline_ms)
    {
        return ADDON_PICK_TIMEOUT;
    }

    return (now_ms - last_poll_ms > (int64_t)ADDON_PICK_WATCH_S * 1000)
           ? ADDON_PICK_IDLE : ADDON_PICK_GOING;
}

uint32_t addon_pick_left_s(int64_t now_ms, int64_t deadline_ms)
{
    int64_t left = deadline_ms - now_ms;

    return (left <= 0) ? 0 : (uint32_t)((left + 999) / 1000);
}

/* ---- the answers ----------------------------------------------------------------------- */

typedef struct
{
    char  *out;
    size_t cap;
    size_t n;
    bool   over;
} jbuf_t;

static void jput(jbuf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void jput(jbuf_t *b, const char *fmt, ...)
{
    va_list ap;

    if (b->over)
    {
        return;
    }

    va_start(ap, fmt);

    int r = vsnprintf(b->out + b->n, b->cap - b->n, fmt, ap);

    va_end(ap);

    if (r < 0 || (size_t)r >= b->cap - b->n)
    {
        b->over = true;
        return;
    }

    b->n += (size_t)r;
}

/* a text with its quote and backslash escaped, control characters as \u00xx */
static void jtext(jbuf_t *b, const char *s)
{
    for (; *s != '\0'; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\')
        {
            jput(b, "\\%c", c);
        }
        else if (c < 0x20 || c >= 0x7f)
        {
            jput(b, "\\u%04x", c);
        }
        else
        {
            jput(b, "%c", c);
        }
    }
}

size_t addon_pick_json(char *out, size_t cap, const addon_pick_view_t *v)
{
    jbuf_t b = { out, cap, 0, false };
    uint8_t order[ADDON_PICK_DEVICES];
    size_t n = (v->table != NULL) ? addon_pick_table_order(v->table, order) : 0;

    jput(&b, "{\"scanning\":%s", v->scanning ? "true" : "false");

    if (v->key != NULL)
    {
        jput(&b, ",\"key\":\"");
        jtext(&b, v->key);
        jput(&b, "\",\"left_s\":%u", (unsigned)v->left_s);
    }

    if (v->error != NULL && v->error[0] != '\0')
    {
        jput(&b, ",\"error\":\"");
        jtext(&b, v->error);
        jput(&b, "\"");
    }

    jput(&b, ",\"devices\":[");

    for (size_t i = 0; i < n; i++)
    {
        const addon_pick_dev_t *d = &v->table->dev[order[i]];
        char addr[18];

        addon_pick_addr_text(addr, sizeof(addr), d->addr);
        jput(&b, "%s{\"addr\":\"%s\",\"random\":%s,\"name\":\"", (i > 0) ? "," : "",
             addr, ((d->addr_type & 1) != 0) ? "true" : "false");
        jtext(&b, d->name);
        jput(&b, "\",\"rssi\":%d}", (int)d->rssi);
    }

    jput(&b, "]}");
    return b.over ? 0 : b.n;
}

size_t addon_pick_json_started(char *out, size_t cap, const char *key, uint32_t left_s)
{
    jbuf_t b = { out, cap, 0, false };

    jput(&b, "{\"scanning\":true,\"key\":\"");
    jtext(&b, key);
    jput(&b, "\",\"left_s\":%u}", (unsigned)left_s);
    return b.over ? 0 : b.n;
}
