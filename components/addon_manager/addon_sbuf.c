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
 * @file addon_sbuf.c
 * @brief PURE: the serial stream buffer (one writer, the USB RX task;
 *        one reader, addon_run; no lock: each index has one writer and is
 *        published with release, read with acquire) and the write rate.
 *        Host-tested.
 */
#include "addon_sbuf.h"

#include <string.h>

#define LOAD(p)     __atomic_load_n((p), __ATOMIC_ACQUIRE)
#define STORE(p, v) __atomic_store_n((p), (v), __ATOMIC_RELEASE)

void addon_sbuf_reset(addon_sbuf_t *b)
{
    memset(b, 0, sizeof(*b));
}

size_t addon_sbuf_put(addon_sbuf_t *b, const uint8_t *data, size_t len,
                      bool gap, uint32_t dropped, int64_t t_ms)
{
    uint32_t tail = LOAD(&b->tail);
    uint32_t seg_tail = LOAD(&b->seg_tail);
    uint32_t head = b->head;
    uint32_t room = ADDON_SBUF_SIZE - (head - tail);
    uint32_t lost = b->lost + dropped;

    lost = (lost < dropped) ? UINT32_MAX : lost;        /* saturates      */

    if (len == 0 && !gap)
    {
        b->lost = lost;
        return 0;
    }

    /* a new segment: a gap, a loss or a quiet marker to tell, the reader
       took everything (the arrival time is this burst's), none yet, or
       the last one is a marker (it holds no bytes) */
    bool fresh = gap || lost != 0 || len == 0 || tail == head ||
                 b->seg_head == seg_tail ||
                 b->seg[(b->seg_head - 1) % ADDON_SBUF_SEGS].marker;
    size_t n = (len < room) ? len : room;

    if (fresh && (b->seg_head - seg_tail >= ADDON_SBUF_SEGS ||
                  (len > 0 && n == 0)))
    {
        b->lost = lost;                 /* told with the next segment     */
        return 0;
    }

    for (size_t i = 0; i < n; i++)
    {
        b->data[(head + (uint32_t)i) % ADDON_SBUF_SIZE] = data[i];
    }

    /* a segment is published before its bytes: the reader loads head
       first, so bytes it sees always come with their segment */
    if (fresh)
    {
        addon_sseg_t *s = &b->seg[b->seg_head % ADDON_SBUF_SEGS];

        s->start = head;
        s->dropped = lost;
        s->t_ms = t_ms;
        s->gap = gap;
        s->marker = (len == 0);
        b->lost = 0;
        STORE(&b->seg_head, b->seg_head + 1);
    }

    STORE(&b->head, head + (uint32_t)n);
    return n;
}

int addon_sbuf_get(addon_sbuf_t *b, uint8_t *out, size_t max, bool *gap,
                   uint32_t *dropped, int64_t *t_ms)
{
    uint32_t head = LOAD(&b->head);         /* first: see put()           */
    uint32_t seg_head = LOAD(&b->seg_head);

    while (b->seg_tail != seg_head)
    {
        const addon_sseg_t *s = &b->seg[b->seg_tail % ADDON_SBUF_SEGS];
        bool last = b->seg_tail + 1 == seg_head;
        uint32_t next = last ? 0
                             : b->seg[(b->seg_tail + 1) % ADDON_SBUF_SEGS].start;
        uint32_t avail = head - b->tail;            /* visible bytes      */
        uint32_t n = last ? avail : next - b->tail;  /* this segment's     */
        bool first = b->told != b->seg_tail + 1;

        n = (n < avail) ? n : avail;

        if (n == 0 && !(first && s->marker))
        {
            if (last || b->tail != next || first)
            {
                return -1;      /* its bytes are on their way, or to come */
            }

            STORE(&b->seg_tail, b->seg_tail + 1);
            continue;
        }

        n = (n < max) ? n : (uint32_t)max;

        for (uint32_t i = 0; i < n; i++)
        {
            out[i] = b->data[(b->tail + i) % ADDON_SBUF_SIZE];
        }

        *gap = first && s->gap;
        *dropped = first ? s->dropped : 0;
        *t_ms = s->t_ms;
        b->told = b->seg_tail + 1;
        STORE(&b->tail, b->tail + n);
        return (int)n;
    }

    return -1;
}

bool addon_sbuf_pending(const addon_sbuf_t *b)
{
    uint32_t head = LOAD(&b->head);
    uint32_t seg_head = LOAD(&b->seg_head);

    return head != b->tail ||
           (b->seg_tail != seg_head &&
            (b->told != b->seg_tail + 1 || b->seg_tail + 1 != seg_head));
}

/* ---- the write rate ------------------------------------------------------ */

bool addon_txrate_take(addon_txrate_t *r, int64_t now_ms, size_t len)
{
    if (r->last_ms == 0)
    {
        r->tokens = ADDON_TX_PER_S;
        r->last_ms = (now_ms != 0) ? now_ms : 1;
    }
    else if (now_ms > r->last_ms)
    {
        uint64_t t = r->tokens +
                     (uint64_t)(now_ms - r->last_ms) * ADDON_TX_PER_S / 1000;

        r->tokens = (t > ADDON_TX_PER_S) ? ADDON_TX_PER_S : (uint32_t)t;
        r->last_ms = now_ms;
    }

    if (len > r->tokens)
    {
        return false;
    }

    r->tokens -= (uint32_t)len;
    return true;
}

void addon_txrate_give(addon_txrate_t *r, size_t unused)
{
    uint64_t t = (uint64_t)r->tokens + unused;

    r->tokens = (t > ADDON_TX_PER_S) ? ADDON_TX_PER_S : (uint32_t)t;
}
