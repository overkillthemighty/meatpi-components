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
 * @file addon_wire.c
 * @brief PURE: the protobuf wire format for add-ons (the `wire` module):
 *        a bounded reader of one message's fields and the writers of a
 *        varint and a tag. Every offset is checked against the bytes'
 *        size before it is read; a malformed message gives false, never a
 *        read past the end. Host-tested and fuzzed (test_wire.c).
 */
#include "addon_lib.h"

#include <string.h>

#define WIRE_FIELD_MAX ((1u << 29) - 1u)

bool addon_wire_varint(const uint8_t *b, size_t end, size_t *off,
                       uint64_t *out)
{
    uint64_t v = 0;
    size_t at = *off;

    for (unsigned i = 0; i < ADDON_WIRE_VARINT_MAX; i++, at++)
    {
        if (at >= end)
        {
            return false;               /* cut short */
        }

        uint8_t c = b[at];

        if (i == ADDON_WIRE_VARINT_MAX - 1 && c > 1)
        {
            return false;               /* past 64 bits */
        }

        v |= (uint64_t)(c & 0x7Fu) << (7u * i);

        if ((c & 0x80u) == 0)
        {
            *out = v;
            *off = at + 1;
            return true;
        }
    }

    return false;                       /* longer than 10 bytes */
}

/* one field's value from @p at; *at moves past it */
static bool field_value(const uint8_t *b, size_t end, size_t *at,
                        addon_wire_field_t *f)
{
    uint64_t v = 0;

    switch (f->wt)
    {
        case ADDON_WT_VARINT:
            return addon_wire_varint(b, end, at, &f->value);

        case ADDON_WT_FIXED64:
        case ADDON_WT_FIXED32:
        {
            size_t n = (f->wt == ADDON_WT_FIXED64) ? 8u : 4u;

            if (end - *at < n)
            {
                return false;
            }

            for (size_t i = 0; i < n; i++)
            {
                v |= (uint64_t)b[*at + i] << (8u * i);  /* little endian */
            }

            f->value = v;
            *at += n;
            return true;
        }

        case ADDON_WT_LEN:
            if (!addon_wire_varint(b, end, at, &v) || v > (uint64_t)(end - *at))
            {
                return false;           /* its bytes past the message */
            }

            f->off = (uint32_t)*at;
            f->len = (uint32_t)v;
            *at += (size_t)v;
            return true;

        default:
            return false;               /* 3, 4: groups; 6, 7: none */
    }
}

bool addon_wire_fields(const uint8_t *b, size_t size, size_t off, size_t len,
                       addon_wire_field_t *out, size_t max, size_t *n)
{
    *n = 0;

    if (b == NULL || out == NULL || off > size || len > size - off ||
        size > UINT32_MAX)
    {
        return false;
    }

    size_t at = off;
    size_t end = off + len;

    while (at < end)
    {
        uint64_t tag;
        addon_wire_field_t f;

        memset(&f, 0, sizeof(f));

        if (*n >= max || !addon_wire_varint(b, end, &at, &tag) ||
            (tag >> 3) == 0 || (tag >> 3) > WIRE_FIELD_MAX)
        {
            return false;
        }

        f.field = (uint32_t)(tag >> 3);
        f.wt = (uint8_t)(tag & 7u);

        if (!field_value(b, end, &at, &f))
        {
            return false;
        }

        out[(*n)++] = f;
    }

    return true;
}

size_t addon_wire_put_varint(uint8_t out[ADDON_WIRE_VARINT_MAX], uint64_t v)
{
    size_t n = 0;

    do
    {
        uint8_t c = (uint8_t)(v & 0x7Fu);

        v >>= 7;
        out[n++] = (v != 0) ? (uint8_t)(c | 0x80u) : c;
    } while (v != 0 && n < ADDON_WIRE_VARINT_MAX);

    return n;
}

size_t addon_wire_put_tag(uint8_t out[ADDON_WIRE_VARINT_MAX], uint32_t field,
                          uint8_t wt)
{
    if (field == 0 || field > WIRE_FIELD_MAX ||
        (wt != ADDON_WT_VARINT && wt != ADDON_WT_FIXED64 &&
         wt != ADDON_WT_LEN && wt != ADDON_WT_FIXED32))
    {
        return 0;
    }

    return addon_wire_put_varint(out, ((uint64_t)field << 3) | wt);
}
