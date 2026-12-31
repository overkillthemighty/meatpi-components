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
 * @file addon_ble_conn_q.c
 * @brief The per-add-on event queue of the Bluetooth connections (2026-12-30), pure and
 *        host-tested: a waiting NOTIFY of the same characteristic is replaced (not in
 *        stream mode, 2026-12-31), the oldest NOTIFY is dropped to make room, and the
 *        gap marks that tell the next notification of a characteristic that one was lost.
 */
#include "addon_ble_conn.h"

#include <string.h>

void addon_cev_set_data(addon_cev_t *ev, const uint8_t *d, size_t n)
{
    size_t k = (n > ADDON_CONN_DATA) ? ADDON_CONN_DATA : n;

    ev->full_len = (uint16_t)(n > 0xFFFF ? 0xFFFF : n);
    ev->len = (uint16_t)k;
    ev->cut = n > ADDON_CONN_DATA;

    if (k > 0 && d != NULL)
    {
        memcpy(ev->data, d, k);
    }
}

void addon_cq_reset(addon_cq_t *q)
{
    q->head = 0;
    q->count = 0;
    q->dropped = 0;
    addon_cq_gap_clear(q);
}

static addon_cev_t *at(addon_cq_t *q, uint8_t i)
{
    return &q->e[(q->head + i) % ADDON_CONN_Q];
}

static bool same_chr_p(const uint8_t svc[16], const uint8_t chr[16], const addon_cev_t *ev)
{
    return memcmp(svc, ev->svc, 16) == 0 && memcmp(chr, ev->chr, 16) == 0;
}

static bool same_chr(const addon_cev_t *a, const addon_cev_t *b)
{
    return same_chr_p(a->svc, a->chr, b);
}

/* ---- the gap marks (2026-12-31) ------------------------------------------------------------ */

void addon_cq_gap_clear(addon_cq_t *q)
{
    memset(q->gap, 0, sizeof(q->gap));
    q->gap_next = 0;
}

void addon_cq_gap_forget(addon_cq_t *q, const uint8_t svc[16], const uint8_t chr[16])
{
    for (uint8_t i = 0; i < ADDON_CONN_SUBS; i++)
    {
        if (q->gap[i].used && memcmp(q->gap[i].svc, svc, 16) == 0 &&
            memcmp(q->gap[i].chr, chr, 16) == 0)
        {
            q->gap[i].used = false;
        }
    }
}

/* the place for a new mark when all are used: one whose characteristic is not subscribed
   (@p subs known), else the next in turn */
static uint8_t gap_victim(addon_cq_t *q, const addon_csubs_t *subs)
{
    if (subs != NULL)
    {
        for (uint8_t i = 0; i < ADDON_CONN_SUBS; i++)
        {
            if (!addon_csubs_has(subs, q->gap[i].svc, q->gap[i].chr))
            {
                return i;
            }
        }
    }

    uint8_t v = q->gap_next;

    q->gap_next = (uint8_t)((q->gap_next + 1) % ADDON_CONN_SUBS);
    return v;
}

/* the characteristic of @p ev lost a notification */
static void gap_mark(addon_cq_t *q, const addon_cev_t *ev, const addon_csubs_t *subs)
{
    int free_at = -1;

    for (uint8_t i = 0; i < ADDON_CONN_SUBS; i++)
    {
        if (q->gap[i].used && same_chr_p(q->gap[i].svc, q->gap[i].chr, ev))
        {
            return;
        }

        if (!q->gap[i].used && free_at < 0)
        {
            free_at = i;
        }
    }

    if (free_at < 0)
    {
        free_at = gap_victim(q, subs);
    }

    q->gap[free_at].used = true;
    memcpy(q->gap[free_at].svc, ev->svc, 16);
    memcpy(q->gap[free_at].chr, ev->chr, 16);
}

/* true (and cleared) when the characteristic of @p ev has a gap marked */
static bool gap_take(addon_cq_t *q, const addon_cev_t *ev)
{
    for (uint8_t i = 0; i < ADDON_CONN_SUBS; i++)
    {
        if (q->gap[i].used && same_chr_p(q->gap[i].svc, q->gap[i].chr, ev))
        {
            q->gap[i].used = false;
            return true;
        }
    }

    return false;
}

/* ---- the queue ---------------------------------------------------------------------------- */

/* removes entry @p i (oldest is 0), keeping the order of the others */
static void drop_at(addon_cq_t *q, uint8_t i)
{
    for (uint8_t k = i; k + 1 < q->count; k++)
    {
        *at(q, k) = *at(q, (uint8_t)(k + 1));
    }

    q->count--;
}

/* a plain NOTIFY: the latest wins, in the place of the first waiting one of its
   characteristic. Any other waiting one of it (a stream subscription that was switched
   to plain) goes, each counted, so the order stays right (2026-12-31). false: none waits */
static bool replace_waiting(addon_cq_t *q, const addon_cev_t *ev, const addon_csubs_t *subs)
{
    int first = -1;

    for (uint8_t i = 0; i < q->count; i++)
    {
        const addon_cev_t *w = at(q, i);

        if (w->kind != ADDON_CEV_NOTIFY || !same_chr(w, ev))
        {
            continue;
        }

        if (first < 0)
        {
            first = i;
            continue;
        }

        drop_at(q, i);
        q->dropped++;
        i--;
    }

    if (first < 0)
    {
        return false;
    }

    *at(q, (uint8_t)first) = *ev;
    q->dropped++;
    gap_mark(q, ev, subs);
    return true;
}

addon_cq_put_t addon_cq_put_subs(addon_cq_t *q, const addon_cev_t *ev,
                                 const addon_csubs_t *subs)
{
    addon_cq_put_t r = ADDON_CQ_PUT;

    /* the latest of a characteristic wins (not for a stream subscription, whose
       notifications each wait their turn) */
    if (ev->kind == ADDON_CEV_NOTIFY && !ev->stream && replace_waiting(q, ev, subs))
    {
        return ADDON_CQ_REPLACED;
    }

    if (q->count >= ADDON_CONN_Q)
    {
        /* make room: the oldest waiting NOTIFY goes */
        uint8_t i = 0;

        while (i < q->count && at(q, i)->kind != ADDON_CEV_NOTIFY)
        {
            i++;
        }

        if (i == q->count)
        {
            return ADDON_CQ_FULL;
        }

        gap_mark(q, at(q, i), subs);
        drop_at(q, i);
        q->dropped++;
        r = ADDON_CQ_MADE_ROOM;
    }

    *at(q, q->count) = *ev;
    q->count++;
    return r;
}

addon_cq_put_t addon_cq_put(addon_cq_t *q, const addon_cev_t *ev)
{
    return addon_cq_put_subs(q, ev, NULL);
}

bool addon_cq_take(addon_cq_t *q, addon_cev_t *out)
{
    if (q->count == 0)
    {
        return false;
    }

    *out = q->e[q->head];
    out->gap = (out->kind == ADDON_CEV_NOTIFY) && gap_take(q, out);
    q->head = (uint8_t)((q->head + 1) % ADDON_CONN_Q);
    q->count--;
    return true;
}

bool addon_cq_pending(const addon_cq_t *q)
{
    return q->count > 0;
}
