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
 * @file addon_ble_conn_core.c
 * @brief The pure rules of the add-ons' Bluetooth connections (2026-12-30),
 *        host-tested: the timing of a lease and of every_s, the gate that
 *        refuses a connect before ble_manager is asked, how a link's end and
 *        a failed connect are put in words, the per-add-on event queue (a
 *        waiting NOTIFY of the same characteristic is replaced, the oldest is
 *        dropped to make room), the table of the requests waiting for their
 *        event, the subscriptions, the address types the scan heard, and the
 *        options of ble.connect with their sentences.
 */
#include "addon_ble_conn.h"

#include <stdio.h>
#include <string.h>

/* ---- timing ------------------------------------------------------------------------- */

uint32_t addon_conn_every_wait_s(int64_t last_ms, int64_t now_ms, uint32_t every_s)
{
    if (last_ms < 0)
    {
        return 0;
    }

    int64_t gone = now_ms - last_ms;

    if (gone < 0)
    {
        gone = 0;                       /* the clock went back: no time passed */
    }

    int64_t left = (int64_t)every_s * 1000 - gone;

    return (left <= 0) ? 0 : (uint32_t)((left + 999) / 1000);
}

int64_t addon_conn_lease_end_ms(int64_t up_ms, uint16_t lease_s)
{
    return up_ms + (int64_t)lease_s * 1000;
}

bool addon_conn_gate(bool perm, bool busy, int64_t last_ms, int64_t now_ms,
                     uint32_t every_s, char *why, size_t n)
{
    if (!perm)
    {
        snprintf(why, n, "ble.connect needs the permission ble.connect");
        return false;
    }

    if (busy)
    {
        snprintf(why, n, "this add-on has a connection already");
        return false;
    }

    uint32_t w = addon_conn_every_wait_s(last_ms, now_ms, every_s);

    if (w != 0)
    {
        snprintf(why, n, "the next connect is allowed in %u s (every_s)", (unsigned)w);
        return false;
    }

    return true;
}

/* ---- the end of a link, a failed connect ------------------------------------------------ */

const char *addon_conn_down_reason(addon_conn_end_t ours, const char *status_word,
                                   uint8_t hci)
{
    if (status_word != NULL && strcmp(status_word, "pairing_refused") == 0)
    {
        return "pairing_refused";
    }

    if (status_word != NULL && strcmp(status_word, "bluetooth_off") == 0)
    {
        return "bluetooth_off";
    }

    /* our end counts when the DOWN is the answer to it: a reason that says the
       device ended it first (not 0 or the local 0x16) wins (2026-12-30) */
    bool local = (hci == 0 || hci == 0x16);

    if (local && ours == ADDON_CONN_END_LEASE)
    {
        return "lease_over";
    }

    if (local && ours == ADDON_CONN_END_CLOSED)
    {
        return "closed";
    }

    return (hci == 0x08) ? "timeout" : "peer";
}

void addon_conn_fail_text(const char *status_word, uint8_t hci, char *out, size_t n)
{
    const char *w = (status_word != NULL && status_word[0] != '\0') ? status_word : "failed";

    if (strcmp(w, "connect_failed") == 0 && hci != 0)
    {
        snprintf(out, n, "connect_failed (HCI 0x%02x)", (unsigned)hci);
    }
    else
    {
        snprintf(out, n, "%s", w);
    }
}

/* ---- the event queue -------------------------------------------------------------------- */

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
    memset(q->gap, 0, sizeof(q->gap));
    q->gap_next = 0;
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
    return memcmp(a->svc, b->svc, 16) == 0 && memcmp(a->chr, b->chr, 16) == 0;
}

/* 2026-12-31: the characteristic of @p ev lost a notification */
static void gap_mark(addon_cq_t *q, const addon_cev_t *ev)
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
        free_at = q->gap_next;
        q->gap_next = (uint8_t)((q->gap_next + 1) % ADDON_CONN_SUBS);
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

/* removes entry @p i (oldest is 0), keeping the order of the others */
static void drop_at(addon_cq_t *q, uint8_t i)
{
    for (uint8_t k = i; k + 1 < q->count; k++)
    {
        *at(q, k) = *at(q, (uint8_t)(k + 1));
    }

    q->count--;
}

addon_cq_put_t addon_cq_put(addon_cq_t *q, const addon_cev_t *ev)
{
    addon_cq_put_t r = ADDON_CQ_PUT;

    if (ev->kind == ADDON_CEV_NOTIFY && !ev->stream)
    {
        /* the latest of a characteristic wins, in the old one's place (2026-12-31: not for
           a stream subscription, whose notifications each wait their turn) */
        for (uint8_t i = 0; i < q->count; i++)
        {
            addon_cev_t *w = at(q, i);

            if (w->kind == ADDON_CEV_NOTIFY && same_chr(w, ev))
            {
                *w = *ev;
                q->dropped++;
                gap_mark(q, ev);
                return ADDON_CQ_REPLACED;
            }
        }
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

        gap_mark(q, at(q, i));
        drop_at(q, i);
        q->dropped++;
        r = ADDON_CQ_MADE_ROOM;
    }

    *at(q, q->count) = *ev;
    q->count++;
    return r;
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

/* ---- the requests waiting ---------------------------------------------------------------- */

void addon_cops_clear(addon_cops_t *t)
{
    memset(t, 0, sizeof(*t));
}

bool addon_cops_add(addon_cops_t *t, uint8_t kind, uint32_t op, bool has_fn,
                    const uint8_t svc[16], const uint8_t chr[16])
{
    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        if (!t->e[i].used)
        {
            t->e[i].used = true;
            t->e[i].kind = kind;
            t->e[i].op = op;
            t->e[i].has_fn = has_fn;
            memcpy(t->e[i].svc, svc, 16);
            memcpy(t->e[i].chr, chr, 16);
            return true;
        }
    }

    return false;
}

bool addon_cops_take(addon_cops_t *t, uint32_t op, addon_cop_t *out)
{
    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        if (t->e[i].used && t->e[i].op == op)
        {
            *out = t->e[i];
            t->e[i].used = false;
            return true;
        }
    }

    return false;
}

bool addon_cops_peek_kind(const addon_cops_t *t, uint32_t op, uint8_t kind)
{
    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        if (t->e[i].used && t->e[i].op == op)
        {
            return t->e[i].kind == kind;
        }
    }

    return false;
}

bool addon_cops_take_any(addon_cops_t *t, addon_cop_t *out)
{
    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        if (t->e[i].used)
        {
            *out = t->e[i];
            t->e[i].used = false;
            return true;
        }
    }

    return false;
}

size_t addon_cops_count(const addon_cops_t *t)
{
    size_t n = 0;

    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        n += t->e[i].used ? 1u : 0u;
    }

    return n;
}

bool addon_cops_has_kind(const addon_cops_t *t, uint8_t kind)
{
    for (size_t i = 0; i < ADDON_CONN_OPS; i++)
    {
        if (t->e[i].used && t->e[i].kind == kind)
        {
            return true;
        }
    }

    return false;
}

/* ---- the subscriptions --------------------------------------------------------------------- */

void addon_csubs_clear(addon_csubs_t *t)
{
    memset(t, 0, sizeof(*t));
}

static addon_csub_t *sub_find(const addon_csubs_t *t, const uint8_t svc[16],
                              const uint8_t chr[16])
{
    for (size_t i = 0; i < ADDON_CONN_SUBS; i++)
    {
        if (t->e[i].used && memcmp(t->e[i].svc, svc, 16) == 0 &&
            memcmp(t->e[i].chr, chr, 16) == 0)
        {
            return (addon_csub_t *)&t->e[i];
        }
    }

    return NULL;
}

bool addon_csubs_stream(const addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16])
{
    const addon_csub_t *e = sub_find(t, svc, chr);

    return e != NULL && e->stream;
}

bool addon_csubs_add(addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16],
                     bool stream, bool *existed)
{
    addon_csub_t *old = sub_find(t, svc, chr);

    *existed = old != NULL;

    if (old != NULL)
    {
        old->stream = stream;           /* 2026-12-31: a new subscribe sets the mode */
        return true;
    }

    for (size_t i = 0; i < ADDON_CONN_SUBS; i++)
    {
        if (!t->e[i].used)
        {
            t->e[i].used = true;
            t->e[i].stream = stream;
            memcpy(t->e[i].svc, svc, 16);
            memcpy(t->e[i].chr, chr, 16);
            return true;
        }
    }

    return false;
}

bool addon_csubs_has(const addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16])
{
    return sub_find(t, svc, chr) != NULL;
}

bool addon_csubs_remove(addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16])
{
    addon_csub_t *e = sub_find(t, svc, chr);

    if (e == NULL)
    {
        return false;
    }

    e->used = false;
    return true;
}

/* ---- the address types the scan heard ------------------------------------------------------ */

void addon_chints_clear(addon_chints_t *h)
{
    memset(h, 0, sizeof(*h));
}

void addon_chints_put(addon_chints_t *h, const uint8_t addr[6], uint8_t type)
{
    for (uint8_t i = 0; i < h->n; i++)
    {
        if (memcmp(h->addr[i], addr, 6) == 0)
        {
            h->type[i] = type;
            return;
        }
    }

    uint8_t k = h->n;

    if (h->n < ADDON_CONN_HINTS)
    {
        h->n++;
    }
    else
    {
        k = h->next;                    /* the oldest is forgotten */
        h->next = (uint8_t)((h->next + 1) % ADDON_CONN_HINTS);
    }

    memcpy(h->addr[k], addr, 6);
    h->type[k] = type;
}

bool addon_chints_get(const addon_chints_t *h, const uint8_t addr[6], uint8_t *type)
{
    for (uint8_t i = 0; i < h->n; i++)
    {
        if (memcmp(h->addr[i], addr, 6) == 0)
        {
            *type = h->type[i];
            return true;
        }
    }

    return false;
}

/* ---- options and texts ------------------------------------------------------------------ */

static int hexv(char c)
{
    return (c >= '0' && c <= '9') ? c - '0'
         : (c >= 'a' && c <= 'f') ? c - 'a' + 10
         : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;
}

bool addon_conn_addr_parse(const char *text, uint8_t addr[6])
{
    uint8_t tmp[6];

    if (text == NULL || strlen(text) != 17)
    {
        return false;
    }

    for (int i = 0; i < 6; i++)
    {
        int hi = hexv(text[i * 3]);
        int lo = hexv(text[i * 3 + 1]);

        if (hi < 0 || lo < 0 || (i < 5 && text[i * 3 + 2] != ':'))
        {
            return false;
        }

        tmp[i] = (uint8_t)(hi * 16 + lo);
    }

    memcpy(addr, tmp, 6);
    return true;
}

bool addon_conn_atype_parse(const char *text, uint8_t *type)
{
    if (text != NULL && strcmp(text, "public") == 0)
    {
        *type = 0;
        return true;
    }

    if (text != NULL && strcmp(text, "random") == 0)
    {
        *type = 1;
        return true;
    }

    return false;
}

bool addon_conn_timeout_ok(int64_t v, char *err, size_t n)
{
    if (v < ADDON_CONN_TIMEOUT_MIN_MS || v > ADDON_CONN_TIMEOUT_MAX_MS)
    {
        snprintf(err, n, "ble.connect: timeout_ms must be %d..%d",
                 ADDON_CONN_TIMEOUT_MIN_MS, ADDON_CONN_TIMEOUT_MAX_MS);
        return false;
    }

    return true;
}

void addon_conn_msg_addr(char *out, size_t n)
{
    snprintf(out, n, "ble.connect: the address must be like aa:bb:cc:dd:ee:ff");
}

void addon_conn_msg_atype(char *out, size_t n)
{
    snprintf(out, n, "ble.connect: addr_type must be \"public\" or \"random\"");
}

void addon_conn_msg_uuid(char *out, size_t n, const char *call)
{
    snprintf(out, n, "ble.%s: a service or characteristic is not a UUID", call);
}

bool addon_conn_sub_opt_key_ok(const char *key, char *err, size_t n)
{
    if (strcmp(key, "stream") == 0)
    {
        return true;
    }

    snprintf(err, n, "ble.subscribe: unknown option %.24s: the only one is stream", key);
    return false;
}

void addon_conn_msg_opt_type(char *out, size_t n, const char *call, const char *key,
                             addon_bo_kind_t kind)
{
    static const char *const WHAT[] =
    {
        [ADDON_BO_INT] = "an integer",
        [ADDON_BO_BOOL] = "true or false",
        [ADDON_BO_LIST] = "a list of texts",
        [ADDON_BO_TEXT] = "a text",
    };

    snprintf(out, n, "ble.%s: %s must be %s", call, key, WHAT[kind]);
}

int addon_conn_refused_text(char *out, size_t n, const char *why)
{
    return snprintf(out, n, "ble.connect refused: %s", why);
}

int addon_conn_notconn_text(char *out, size_t n, const char *call)
{
    return snprintf(out, n, "ble.%s: %s", call, ADDON_CONN_NOT_CONNECTED);
}

int addon_conn_call_refused_text(char *out, size_t n, const char *call, const char *why)
{
    return snprintf(out, n, "ble.%s refused: %s", call, why);
}

void addon_conn_op_key(char *out, size_t n, uint32_t op)
{
    snprintf(out, n, "op:%u", (unsigned)op);
}

void addon_conn_sub_key(char *out, size_t n, const uint8_t svc[16], const uint8_t chr[16])
{
    static const char HEX[] = "0123456789abcdef";
    size_t k = 0;

    if (n < 4 + 64 + 1)
    {
        if (n > 0)
        {
            out[0] = '\0';
        }

        return;
    }

    memcpy(out, "sub:", 4);
    k = 4;

    for (int i = 0; i < 16; i++)
    {
        out[k++] = HEX[svc[i] >> 4];
        out[k++] = HEX[svc[i] & 15];
    }

    for (int i = 0; i < 16; i++)
    {
        out[k++] = HEX[chr[i] >> 4];
        out[k++] = HEX[chr[i] & 15];
    }

    out[k] = '\0';
}
