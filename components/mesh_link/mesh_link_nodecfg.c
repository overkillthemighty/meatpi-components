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
 * @file mesh_link_nodecfg.c
 * @brief Node configuration out of the handshake frames (pure, 2026-12-10).
 *
 * Field numbers (meshtastic/protobufs, checked against the official python
 * protobufs by tools/check_meshtastic_contract.py): FromRadio config 5,
 * moduleConfig 9, metadata 13; Config device 1 {role 1, rebroadcast_mode 6},
 * power 3 {is_power_saving 1}, network 4 {wifi_enabled 1}, bluetooth 7
 * {enabled 1, mode 2}, security 8 {admin_key 3 (repeated),
 * admin_channel_enabled 8}; ModuleConfig mqtt 1 {enabled 1}, store_forward
 * 4 {enabled 1, is_server 6}; DeviceMetadata.firmware_version 1.
 */
#include "mesh_link_nodecfg.h"

#include <stdio.h>
#include <string.h>

#include "mesh_link_pb_wire.h"

void ml_nodecfg_init(ml_nodecfg_t *c)
{
    memset(c, 0, sizeof(*c));
}

static uint8_t clamp8(uint64_t v)
{
    return (v > 255) ? 255 : (uint8_t)v;
}

/* A section made of up to two varint fields: fa -> *a, fb -> *b (b may be
 * NULL, fb 0). Everything else is skipped. */
static void two_fields(rd_t *r, uint32_t fa, uint64_t *a, uint32_t fb,
                       uint64_t *b)
{
    uint32_t f;
    uint32_t wt;

    *a = 0;
    if (b != NULL)
    {
        *b = 0;
    }
    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        uint64_t v;

        if (f == fa && wt == WT_VARINT)
        {
            if (rd_varint(r, &v))
            {
                *a = v;
            }
        }
        else if (b != NULL && f == fb && wt == WT_VARINT)
        {
            if (rd_varint(r, &v))
            {
                *b = v;
            }
        }
        else
        {
            (void)rd_skip(r, wt);
        }
    }
}

/* SecurityConfig: admin_key (3, repeated bytes) counted, admin_channel (8) */
static void sec_security(rd_t *r, ml_nodecfg_t *c)
{
    uint32_t f;
    uint32_t wt;
    rd_t sub;

    c->n_admin_keys = 0;
    c->admin_channel_enabled = false;
    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        uint64_t v;

        if (f == 3 && wt == WT_LEN)
        {
            if (rd_len(r, &sub) && c->n_admin_keys < 255)
            {
                c->n_admin_keys++;
            }
        }
        else if (f == 8 && wt == WT_VARINT)
        {
            if (rd_varint(r, &v))
            {
                c->admin_channel_enabled = (v != 0);
            }
        }
        else
        {
            (void)rd_skip(r, wt);
        }
    }
}

/* Config { oneof payload_variant }: the section it holds */
static void walk_config(rd_t *r, ml_nodecfg_t *c)
{
    uint32_t f;
    uint32_t wt;
    rd_t sub;
    uint64_t a;
    uint64_t b;

    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        if (wt != WT_LEN || !(f == 1 || f == 3 || f == 4 || f == 7 || f == 8))
        {
            (void)rd_skip(r, wt);
            continue;
        }
        if (!rd_len(r, &sub))
        {
            return;
        }
        if (f == 1)
        {
            two_fields(&sub, 1, &a, 6, &b);
            c->role = clamp8(a);
            c->rebroadcast_mode = clamp8(b);
            c->seen |= ML_NC_DEVICE;
        }
        else if (f == 3)
        {
            two_fields(&sub, 1, &a, 0, NULL);
            c->is_power_saving = (a != 0);
            c->seen |= ML_NC_POWER;
        }
        else if (f == 4)
        {
            two_fields(&sub, 1, &a, 0, NULL);
            c->wifi_enabled = (a != 0);
            c->seen |= ML_NC_NETWORK;
        }
        else if (f == 7)
        {
            two_fields(&sub, 1, &a, 2, &b);
            c->bt_enabled = (a != 0);
            c->bt_mode = clamp8(b);
            c->seen |= ML_NC_BLUETOOTH;
        }
        else
        {
            sec_security(&sub, c);
            c->seen |= ML_NC_SECURITY;
        }
        if (!sub.ok)
        {
            r->ok = false;
        }
    }
}

/* ModuleConfig { oneof }: mqtt (1), store_forward (4) */
static void walk_module(rd_t *r, ml_nodecfg_t *c)
{
    uint32_t f;
    uint32_t wt;
    rd_t sub;
    uint64_t a;
    uint64_t b;

    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        if (wt != WT_LEN || !(f == 1 || f == 4))
        {
            (void)rd_skip(r, wt);
            continue;
        }
        if (!rd_len(r, &sub))
        {
            return;
        }
        if (f == 1)
        {
            two_fields(&sub, 1, &a, 0, NULL);
            c->mqtt_enabled = (a != 0);
            c->seen |= ML_NC_MQTT;
        }
        else
        {
            two_fields(&sub, 1, &a, 6, &b);
            c->sf_enabled = (a != 0);
            c->sf_server = (b != 0);
            c->seen |= ML_NC_SF;
        }
        if (!sub.ok)
        {
            r->ok = false;
        }
    }
}

/* DeviceMetadata: firmware_version (1) */
static void walk_meta(rd_t *r, ml_nodecfg_t *c)
{
    uint32_t f;
    uint32_t wt;
    rd_t sub;

    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        if (f != 1 || wt != WT_LEN)
        {
            (void)rd_skip(r, wt);
            continue;
        }
        if (!rd_len(r, &sub))
        {
            return;
        }

        size_t n = (size_t)(sub.end - sub.p);
        size_t k = 0;

        for (; k < n && k < ML_NC_FW_MAX; k++)
        {
            uint8_t ch = sub.p[k];

            c->fw[k] = (ch >= 0x20 && ch < 0x7F) ? (char)ch : '?';
        }
        c->fw[k] = '\0';
        c->seen |= ML_NC_META;
    }
}

bool ml_nodecfg_feed(ml_nodecfg_t *c, const uint8_t *buf, size_t len)
{
    rd_t r = { buf, buf + len, buf != NULL || len == 0 };
    ml_nodecfg_t work = *c;                  /* committed per whole variant */
    uint32_t f;
    uint32_t wt;
    rd_t sub;

    while (r.ok && r.p < r.end && rd_tag(&r, &f, &wt))
    {
        if (wt != WT_LEN || !(f == 5 || f == 9 || f == 13))
        {
            (void)rd_skip(&r, wt);           /* packet, my_info, the rest */
            continue;
        }
        if (!rd_len(&r, &sub))
        {
            break;
        }
        if (f == 5)
        {
            walk_config(&sub, &work);
        }
        else if (f == 9)
        {
            walk_module(&sub, &work);
        }
        else
        {
            walk_meta(&sub, &work);
        }
        if (!sub.ok)
        {
            r.ok = false;
        }
        else
        {
            *c = work;
        }
    }
    return r.ok;
}

/* ---- warnings ------------------------------------------------------------ */

static const char *const WORDS[ML_NW_COUNT] =
{
    "bluetooth_on", "bluetooth_no_pin", "store_forward_server",
    "admin_channel", "mqtt_on", "wifi_on", "power_saving", "no_rebroadcast",
};

uint16_t ml_nodecfg_warnings(const ml_nodecfg_t *c)
{
    uint16_t m = 0;
    bool bt = (c->seen & ML_NC_BLUETOOTH) && c->bt_enabled;
    bool quiet = c->role == ML_ROLE_CLIENT_MUTE ||
                 c->rebroadcast_mode == ML_REBROADCAST_NONE;

    if (bt)
    {
        m |= ML_NW_BLUETOOTH_ON;
    }
    if (bt && c->bt_mode == ML_BT_NO_PIN)
    {
        m |= ML_NW_BLUETOOTH_NOPIN;
    }
    if ((c->seen & ML_NC_SF) && c->sf_enabled && c->sf_server)
    {
        m |= ML_NW_SF_SERVER;
    }
    if ((c->seen & ML_NC_SECURITY) && c->admin_channel_enabled)
    {
        m |= ML_NW_ADMIN_CHANNEL;
    }
    if ((c->seen & ML_NC_MQTT) && c->mqtt_enabled)
    {
        m |= ML_NW_MQTT_ON;
    }
    if ((c->seen & ML_NC_NETWORK) && c->wifi_enabled)
    {
        m |= ML_NW_WIFI_ON;
    }
    if ((c->seen & ML_NC_POWER) && c->is_power_saving)
    {
        m |= ML_NW_POWER_SAVING;
    }
    if ((c->seen & ML_NC_DEVICE) && quiet)
    {
        m |= ML_NW_NO_REBROADCAST;
    }
    return m;
}

const char *ml_nodecfg_word(unsigned n)
{
    return (n < ML_NW_COUNT) ? WORDS[n] : NULL;
}

unsigned ml_nodecfg_list(uint16_t mask, char *buf, size_t cap)
{
    unsigned count = 0;
    size_t at = 0;
    bool full = false;

    if (cap == 0)
    {
        return 0;
    }
    buf[0] = '\0';
    for (unsigned i = 0; i < ML_NW_COUNT; i++)
    {
        if (!(mask & (1u << i)))
        {
            continue;
        }

        count++;
        if (full)
        {
            continue;
        }

        int n = snprintf(buf + at, cap - at, "%s%s", at ? "," : "", WORDS[i]);

        if (n > 0 && (size_t)n < cap - at)
        {
            at += (size_t)n;
        }
        else
        {
            buf[at] = '\0';               /* does not fit whole: stop here */
            full = true;
        }
    }
    return count;
}
