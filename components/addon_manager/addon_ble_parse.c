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
 * @file addon_ble_parse.c
 * @brief PURE (2026-12-28): the advertising payload of a Bluetooth report
 *        read into what an add-on is shown (flags, the names, the UUID
 *        lists, the service data, the manufacturer data), and the UUIDs'
 *        text. Reads bytes from the air: every length is checked and a
 *        malformed structure is skipped, never trusted. Host-tested.
 */
#include "addon_ble.h"

#include <stdio.h>
#include <string.h>

/* the Bluetooth base UUID 00000000-0000-1000-8000-00805F9B34FB, on the air
   (least significant byte first); bytes 12 to 15 are the short UUID */
static const uint8_t BASE[12] =
{
    0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00,
};

bool addon_uuid_expand(const uint8_t *raw, size_t n, addon_uuid_t *out)
{
    if (raw == NULL || out == NULL || (n != 2 && n != 4 && n != 16))
    {
        return false;
    }

    if (n == 16)
    {
        memcpy(out->b, raw, 16);
        return true;
    }

    memcpy(out->b, BASE, sizeof(BASE));
    memset(out->b + 12, 0, 4);
    memcpy(out->b + 12, raw, n);
    return true;
}

static int hexval(char c)
{
    return (c >= '0' && c <= '9') ? c - '0'
         : (c >= 'a' && c <= 'f') ? c - 'a' + 10
         : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
}

bool addon_uuid_parse(const char *text, addon_uuid_t *out)
{
    uint8_t be[16];             /* the digits, most significant first */
    size_t digits = 0;
    size_t len = (text != NULL) ? strlen(text) : 0;

    if (out == NULL || (len != 4 && len != 8 && len != 32 && len != 36))
    {
        return false;
    }

    for (size_t i = 0; i < len; i++)
    {
        if (len == 36 && (i == 8 || i == 13 || i == 18 || i == 23))
        {
            if (text[i] != '-')
            {
                return false;
            }

            continue;
        }

        int v = hexval(text[i]);

        if (v < 0)
        {
            return false;
        }

        if ((digits & 1) == 0)
        {
            be[digits / 2] = (uint8_t)(v << 4);
        }
        else
        {
            be[digits / 2] |= (uint8_t)v;
        }

        digits++;
    }

    uint8_t raw[16];
    size_t n = digits / 2;

    for (size_t i = 0; i < n; i++)
    {
        raw[i] = be[n - 1 - i];     /* to the order on the air */
    }

    return addon_uuid_expand(raw, n, out);
}

void addon_uuid_format(const addon_uuid_t *u, char *out, size_t cap)
{
    const uint8_t *b = u->b;

    if (memcmp(b, BASE, sizeof(BASE)) == 0)
    {
        if (b[14] == 0 && b[15] == 0)
        {
            snprintf(out, cap, "%02X%02X", b[13], b[12]);
        }
        else
        {
            snprintf(out, cap, "%02X%02X%02X%02X", b[15], b[14], b[13], b[12]);
        }

        return;
    }

    snprintf(out, cap, "%02x%02x%02x%02x-%02x%02x-%02x%02x-%02x%02x-"
             "%02x%02x%02x%02x%02x%02x",
             b[15], b[14], b[13], b[12], b[11], b[10], b[9], b[8], b[7], b[6],
             b[5], b[4], b[3], b[2], b[1], b[0]);
}

/* ---- the payload ---------------------------------------------------------- */

enum
{
    AD_FLAGS = 0x01,
    AD_UUID16_PART = 0x02, AD_UUID16_ALL = 0x03,
    AD_UUID32_PART = 0x04, AD_UUID32_ALL = 0x05,
    AD_UUID128_PART = 0x06, AD_UUID128_ALL = 0x07,
    AD_NAME_SHORT = 0x08, AD_NAME_COMPLETE = 0x09,
    AD_SVC16 = 0x16, AD_SVC32 = 0x20, AD_SVC128 = 0x21,
    AD_MFG = 0xFF,
};

static void add_uuids(addon_ad_t *o, const uint8_t *p, size_t n, size_t size)
{
    for (size_t i = 0; i + size <= n && o->n_uuids < ADDON_AD_UUIDS_MAX;
         i += size)
    {
        (void)addon_uuid_expand(p + i, size, &o->uuid[o->n_uuids++]);
    }
}

/* service data: the UUID of @p size bytes, then the bytes; @p off is where
   the structure's data begins in the payload */
static void add_svc(addon_ad_t *o, const uint8_t *p, size_t n, size_t size,
                    size_t off)
{
    if (n < size || o->n_svc >= ADDON_AD_SVC_MAX)
    {
        return;
    }

    (void)addon_uuid_expand(p, size, &o->svc[o->n_svc].uuid);
    o->svc[o->n_svc].off = (uint8_t)(off + size);
    o->svc[o->n_svc].len = (uint8_t)(n - size);
    o->n_svc++;
}

static void one(addon_ad_t *o, uint8_t type, const uint8_t *p, size_t n,
                size_t off)
{
    switch (type)
    {
        case AD_FLAGS:
            if (n >= 1)
            {
                o->has_flags = true;
                o->flags = p[0];
            }
            break;

        case AD_UUID16_PART: case AD_UUID16_ALL: add_uuids(o, p, n, 2); break;
        case AD_UUID32_PART: case AD_UUID32_ALL: add_uuids(o, p, n, 4); break;
        case AD_UUID128_PART: case AD_UUID128_ALL: add_uuids(o, p, n, 16); break;

        case AD_NAME_SHORT:
        case AD_NAME_COMPLETE:
            if (n > 0 && (type == AD_NAME_COMPLETE || !o->name_complete))
            {
                o->has_name = true;
                o->name_complete = (type == AD_NAME_COMPLETE);
                o->name_off = (uint8_t)off;
                o->name_len = (uint8_t)n;
            }
            break;

        case AD_SVC16: add_svc(o, p, n, 2, off); break;
        case AD_SVC32: add_svc(o, p, n, 4, off); break;
        case AD_SVC128: add_svc(o, p, n, 16, off); break;

        case AD_MFG:
            if (n >= 2 && !o->has_mfg)
            {
                o->has_mfg = true;
                o->mfg_off = (uint8_t)off;
                o->mfg_len = (uint8_t)n;
            }
            break;

        default:
            break;
    }
}

void addon_ad_parse(const uint8_t *d, size_t len, addon_ad_t *out)
{
    memset(out, 0, sizeof(*out));

    if (d == NULL)
    {
        return;
    }

    if (len > ADDON_AD_MAX)
    {
        len = ADDON_AD_MAX;
    }

    size_t i = 0;

    while (i < len)
    {
        size_t l = d[i];                /* type and data */

        if (l == 0 || i + 1 + l > len)
        {
            break;                      /* padding, or it runs past the end */
        }

        one(out, d[i + 1], d + i + 2, l - 1, i + 2);
        i += 1 + l;
    }
}
