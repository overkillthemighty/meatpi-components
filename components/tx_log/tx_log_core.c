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
 * @file tx_log_core.c
 * @brief Pure transmit-log logic (no IDF deps): see tx_log_core.h.
 */
#include "tx_log_core.h"

#include <stdio.h>
#include <string.h>

/* ---- chip line assembly ---------------------------------------------------- */

static void copy_task(char *dst, const char *task)
{
    size_t i = 0;

    if (task != NULL)
    {
        for (; i < TXL_TASK_MAX && task[i] != '\0'; i++)
        {
            unsigned char c = (unsigned char)task[i];

            dst[i] = (c < 0x20 || c > 0x7E || c == ',') ? '_' : (char)c;
        }
    }

    if (i == 0)
    {
        dst[i++] = '-';
    }

    dst[i] = '\0';
}

void txl_asm_init(txl_asm_t *a)
{
    memset(a, 0, sizeof(*a));
}

bool txl_asm_pending(const txl_asm_t *a)
{
    return a->len > 0;
}

void txl_asm_flush(txl_asm_t *a, txl_line_cb_t cb, void *ctx)
{
    if (a->len == 0)
    {
        return;
    }

    if (a->cut)
    {
        memcpy(a->buf + a->len, "...", 3);
        a->len += 3;
    }

    a->buf[a->len] = '\0';

    if (cb != NULL)
    {
        cb(ctx, a->t_ms, a->task, a->buf);
    }

    a->len = 0;
    a->cut = false;
}

static void asm_add(txl_asm_t *a, uint8_t c)
{
    static const char HEX[] = "0123456789ABCDEF";
    bool plain = (c >= 0x20 && c <= 0x7E);
    size_t need = plain ? 1u : 4u;

    if (a->cut)
    {
        return;
    }

    if (a->len + need > TXL_PAYLOAD_MAX)
    {
        a->cut = true;
        return;
    }

    if (plain)
    {
        a->buf[a->len++] = (char)c;
        return;
    }

    a->buf[a->len++] = '\\';
    a->buf[a->len++] = 'x';
    a->buf[a->len++] = HEX[c >> 4];
    a->buf[a->len++] = HEX[c & 0x0F];
}

void txl_asm_feed(txl_asm_t *a, uint32_t now_ms, const char *task,
                  const uint8_t *data, size_t len, txl_line_cb_t cb, void *ctx)
{
    char who[TXL_TASK_MAX + 1];

    copy_task(who, task);

    if (a->len > 0 && strcmp(who, a->task) != 0)
    {
        txl_asm_flush(a, cb, ctx); /* another writer: the old line ends */
    }

    for (size_t i = 0; i < len; i++)
    {
        if (data[i] == '\r' || data[i] == '\n')
        {
            txl_asm_flush(a, cb, ctx);
            continue;
        }

        if (a->len == 0 && !a->cut)
        {
            a->t_ms = now_ms;
            memcpy(a->task, who, sizeof(who));
        }

        asm_add(a, data[i]);
    }
}

/* ---- formatting --------------------------------------------------------------- */

/** What an snprintf that returned @p w added to a buffer with @p room left. */
static size_t adv(int w, size_t room)
{
    return (w > 0 && (size_t)w < room) ? (size_t)w : room - 1;
}

size_t txl_fmt_can(char *out, size_t cap, uint32_t id, bool ext, bool rtr,
                   uint8_t dlc, const uint8_t *data)
{
    size_t n;

    if (cap == 0)
    {
        return 0;
    }

    if (dlc > 8)
    {
        dlc = 8;
    }

    if (ext)
    {
        n = adv(snprintf(out, cap, "%08lXx",
                         (unsigned long)(id & 0x1FFFFFFFu)), cap);
    }
    else
    {
        n = adv(snprintf(out, cap, "%03lX", (unsigned long)(id & 0x7FFu)),
                cap);
    }

    if (rtr && n + 1 < cap)
    {
        out[n++] = 'r';
        out[n] = '\0';
    }

    n += adv(snprintf(out + n, cap - n, " %u", (unsigned)dlc), cap - n);

    for (uint8_t i = 0; !rtr && i < dlc; i++)
    {
        n += adv(snprintf(out + n, cap - n, " %02X",
                          data != NULL ? (unsigned)data[i] : 0u), cap - n);
    }

    return n;
}

size_t txl_fmt_line(char *out, size_t cap, uint32_t uptime_ms,
                    int64_t epoch_ms, const char *task, const char *kind,
                    const char *payload)
{
    char who[TXL_TASK_MAX + 1];
    char head[80];
    size_t n;

    if (cap < 2)
    {
        return 0;
    }

    copy_task(who, task);

    if (epoch_ms >= 0)
    {
        n = adv(snprintf(head, sizeof(head), "%lu,%lld,%s,%s,",
                         (unsigned long)uptime_ms, (long long)epoch_ms, who,
                         kind), sizeof(head));
    }
    else
    {
        n = adv(snprintf(head, sizeof(head), "%lu,,%s,%s,",
                         (unsigned long)uptime_ms, who, kind), sizeof(head));
    }

    if (n > cap - 2)
    {
        n = cap - 2;
    }

    memcpy(out, head, n);

    for (const char *p = payload; p != NULL && *p != '\0' && n < cap - 2; p++)
    {
        unsigned char c = (unsigned char)*p;

        out[n++] = (c < 0x20) ? ' ' : (char)c;
    }

    out[n++] = '\n';
    out[n] = '\0';
    return n;
}

uint32_t txl_line_uptime(const char *line)
{
    uint32_t v = 0;

    while (*line >= '0' && *line <= '9')
    {
        v = v * 10u + (uint32_t)(*line - '0');
        line++;
    }

    return v;
}

size_t txl_filter_since(const char *in, size_t len, uint32_t since_ms,
                        char *out)
{
    size_t o = 0;
    size_t i = 0;

    while (i < len)
    {
        const char *nl = memchr(in + i, '\n', len - i);
        size_t n = (nl != NULL) ? (size_t)(nl - (in + i)) + 1 : len - i;

        if (txl_line_uptime(in + i) >= since_ms)
        {
            memmove(out + o, in + i, n);
            o += n;
        }

        i += n;
    }

    return o;
}

/* ---- the text ring ---------------------------------------------------------------- */

void txl_ring_init(txl_ring_t *r, char *buf, uint32_t size)
{
    memset(r, 0, sizeof(*r));
    r->buf = buf;
    r->size = size;
}

static void ring_drop_oldest(txl_ring_t *r)
{
    uint64_t p = r->start;

    while (p < r->end && r->buf[p % r->size] != '\n')
    {
        p++;
    }

    r->start = (p < r->end) ? p + 1 : r->end;
    r->dropped_lines++;
}

bool txl_ring_push(txl_ring_t *r, const char *line, size_t len)
{
    if (len == 0 || len > r->size || line[len - 1] != '\n')
    {
        return false;
    }

    while ((uint64_t)r->size - (r->end - r->start) < len)
    {
        ring_drop_oldest(r);
    }

    for (size_t i = 0; i < len; i++)
    {
        r->buf[(r->end + i) % r->size] = line[i];
    }

    r->end += len;
    return true;
}

size_t txl_ring_read(const txl_ring_t *r, uint64_t *cursor, char *out,
                     size_t cap)
{
    if (*cursor < r->start)
    {
        *cursor = r->start;
    }

    if (*cursor > r->end)
    {
        *cursor = r->end;
    }

    uint64_t avail = r->end - *cursor;
    size_t take = (avail < cap) ? (size_t)avail : cap;
    size_t n = take;

    for (size_t i = 0; i < take; i++)
    {
        out[i] = r->buf[(*cursor + i) % r->size];
    }

    if (take < avail)
    {
        while (n > 0 && out[n - 1] != '\n')
        {
            n--; /* whole lines only */
        }
    }

    *cursor += n;
    return n;
}

uint64_t txl_ring_pending(const txl_ring_t *r, uint64_t cursor)
{
    if (cursor < r->start)
    {
        cursor = r->start;
    }

    return (cursor < r->end) ? r->end - cursor : 0;
}

/* ---- files -------------------------------------------------------------------------- */

size_t txl_file_name(char *out, size_t cap, uint32_t boot, uint32_t part)
{
    int w = snprintf(out, cap, "tx_%06lu_%02lu.csv", (unsigned long)boot,
                     (unsigned long)(part % 100u));

    return (w > 0 && (size_t)w < cap) ? (size_t)w : 0;
}

bool txl_file_key(const char *name, uint32_t *key)
{
    unsigned boot = 0;
    unsigned part = 0;
    int used = 0;

    if (sscanf(name, "tx_%u_%u.csv%n", &boot, &part, &used) != 2 ||
        used == 0 || name[used] != '\0' || part >= 100u)
    {
        return false;
    }

    *key = boot * 100u + part;
    return true;
}

int txl_prune_victims(uint32_t *keys, int n, int keep)
{
    for (int i = 1; i < n; i++)
    {
        uint32_t k = keys[i];
        int j = i - 1;

        while (j >= 0 && keys[j] > k)
        {
            keys[j + 1] = keys[j];
            j--;
        }

        keys[j + 1] = k;
    }

    return (n > keep) ? n - keep : 0;
}

bool txl_rotate_needed(uint32_t size, uint32_t add, uint32_t cap)
{
    return size > 0 && (uint64_t)size + add > cap;
}
