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
 * @file mesh_link_pb_wire.h
 * @brief The protobuf wire reader shared by the pure decoders (private,
 *        static inline: mesh_link_pb.c, mesh_link_nodecfg.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ML_START1 0x94
#define ML_START2 0xC3

/* wire types */
enum { WT_VARINT = 0, WT_I64 = 1, WT_LEN = 2, WT_I32 = 5 };

/* ---- the wire walker ---------------------------------------------------- */

typedef struct
{
    const uint8_t *p;
    const uint8_t *end;
    bool ok;
} rd_t;

static inline bool rd_varint(rd_t *r, uint64_t *v)
{
    uint64_t out = 0;

    for (int shift = 0; shift < 64; shift += 7)
    {
        if (r->p >= r->end)
        {
            r->ok = false;
            return false;
        }
        uint8_t b = *r->p++;
        out |= (uint64_t)(b & 0x7F) << shift;
        if ((b & 0x80) == 0)
        {
            *v = out;
            return true;
        }
    }
    r->ok = false;                           /* more than 10 bytes */
    return false;
}

static inline bool rd_fixed32(rd_t *r, uint32_t *v)
{
    if (r->end - r->p < 4)
    {
        r->ok = false;
        return false;
    }
    *v = (uint32_t)r->p[0] | ((uint32_t)r->p[1] << 8) |
         ((uint32_t)r->p[2] << 16) | ((uint32_t)r->p[3] << 24);
    r->p += 4;
    return true;
}

/* a length-delimited field: its bytes as a sub-reader */
static inline bool rd_len(rd_t *r, rd_t *sub)
{
    uint64_t n;

    if (!rd_varint(r, &n))
    {
        return false;
    }
    if (n > (uint64_t)(r->end - r->p))
    {
        r->ok = false;
        return false;
    }
    sub->p = r->p;
    sub->end = r->p + n;
    sub->ok = true;
    r->p += n;
    return true;
}

static inline bool rd_skip(rd_t *r, uint32_t wt)
{
    uint64_t v;
    rd_t sub;

    switch (wt)
    {
        case WT_VARINT:
            return rd_varint(r, &v);
        case WT_I64:
            if (r->end - r->p < 8)
            {
                r->ok = false;
                return false;
            }
            r->p += 8;
            return true;
        case WT_LEN:
            return rd_len(r, &sub);
        case WT_I32:
            if (r->end - r->p < 4)
            {
                r->ok = false;
                return false;
            }
            r->p += 4;
            return true;
        default:
            r->ok = false;                   /* groups and the rest: never */
            return false;
    }
}

/* a scalar uint32 whatever its wire type (fixed32 or varint) */
static inline bool rd_u32(rd_t *r, uint32_t wt, uint32_t *v)
{
    uint64_t x;

    if (wt == WT_I32)
    {
        return rd_fixed32(r, v);
    }
    if (wt == WT_VARINT && rd_varint(r, &x))
    {
        *v = (uint32_t)x;
        return true;
    }
    if (wt != WT_VARINT)
    {
        r->ok = false;
    }
    return false;
}

static inline bool rd_tag(rd_t *r, uint32_t *field, uint32_t *wt)
{
    uint64_t t;

    if (!rd_varint(r, &t))
    {
        return false;
    }
    *field = (uint32_t)(t >> 3);
    *wt = (uint32_t)(t & 7);
    if (*field == 0)
    {
        r->ok = false;                       /* field 0 does not exist */
        return false;
    }
    return true;
}
