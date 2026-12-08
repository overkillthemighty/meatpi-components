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

    if (len == 1 && data[0] == ' ' && a->len == 0)
    {
        /* the monitor stop is one SPACE and no CR: no line would ever end */
        if (cb != NULL)
        {
            cb(ctx, now_ms, who, TXL_MONITOR_STOP);
        }

        return;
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

/* ---- formatting (no printf: it runs on every sender's stack) ------------------ */

size_t txl_fmt_u64(char *out, uint64_t v)
{
    char tmp[21];
    size_t t = 0;
    size_t n = 0;

    do
    {
        tmp[t++] = (char)('0' + (int)(v % 10u));
        v /= 10u;
    } while (v > 0);

    while (t > 0)
    {
        out[n++] = tmp[--t];
    }

    out[n] = '\0';
    return n;
}

/** Append @p s while it fits in @p limit characters. */
static void put_str(char *out, size_t *n, size_t limit, const char *s)
{
    while (*s != '\0' && *n < limit)
    {
        out[(*n)++] = *s++;
    }
}

/** Append @p digits hex digits of @p v, or nothing when they do not fit. */
static bool put_hex(char *out, size_t *n, size_t limit, uint32_t v,
                    int digits)
{
    static const char HEX[] = "0123456789ABCDEF";

    if (*n + (size_t)digits > limit)
    {
        return false;
    }

    for (int i = digits - 1; i >= 0; i--)
    {
        out[(*n)++] = HEX[(v >> (4 * i)) & 0x0Fu];
    }

    return true;
}

size_t txl_fmt_can(char *out, size_t cap, uint32_t id, bool ext, bool rtr,
                   uint8_t dlc, const uint8_t *data)
{
    size_t n = 0;
    size_t limit;

    if (cap == 0)
    {
        return 0;
    }

    limit = cap - 1;

    if (dlc > 8)
    {
        dlc = 8;
    }

    if (ext)
    {
        if (put_hex(out, &n, limit, id & 0x1FFFFFFFu, 8))
        {
            put_str(out, &n, limit, "x");
        }
    }
    else
    {
        put_hex(out, &n, limit, id & 0x7FFu, 3);
    }

    if (rtr)
    {
        put_str(out, &n, limit, "r");
    }

    if (n + 2 <= limit)
    {
        out[n++] = ' ';
        out[n++] = (char)('0' + dlc);
    }

    for (uint8_t i = 0; !rtr && i < dlc && n + 3 <= limit; i++)
    {
        out[n++] = ' ';
        put_hex(out, &n, limit, data != NULL ? data[i] : 0u, 2);
    }

    out[n] = '\0';
    return n;
}

size_t txl_fmt_line(char *out, size_t cap, uint32_t uptime_ms,
                    int64_t epoch_ms, const char *task, const char *kind,
                    const char *payload)
{
    char who[TXL_TASK_MAX + 1];
    char num[21];
    size_t n = 0;
    size_t limit;

    if (cap < 2)
    {
        return 0;
    }

    limit = cap - 2; /* room for the newline and the NUL */
    copy_task(who, task);
    txl_fmt_u64(num, uptime_ms);
    put_str(out, &n, limit, num);
    put_str(out, &n, limit, ",");

    if (epoch_ms >= 0)
    {
        txl_fmt_u64(num, (uint64_t)epoch_ms);
        put_str(out, &n, limit, num);
    }

    put_str(out, &n, limit, ",");
    put_str(out, &n, limit, who);
    put_str(out, &n, limit, ",");
    put_str(out, &n, limit, kind);
    put_str(out, &n, limit, ",");

    for (const char *p = payload; p != NULL && *p != '\0' && n < limit; p++)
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

    if (r->start >= r->watch)
    {
        r->lost_lines++; /* the writer never had this one */
    }

    while (p < r->end && r->buf[p % r->size] != '\n')
    {
        p++;
    }

    r->start = (p < r->end) ? p + 1 : r->end;
    r->dropped_lines++;
}

uint32_t txl_ring_take_lost(txl_ring_t *r)
{
    uint32_t n = r->lost_lines;

    r->lost_lines = 0;
    return n;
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

uint32_t txl_choose_id(uint32_t counter, uint32_t max_id)
{
    uint32_t id = max_id + 1u;

    if (counter >= TXL_ID_LIMIT)
    {
        counter = 0; /* out of range: as if missing */
    }

    if (counter > id)
    {
        id = counter;
    }

    return (id == 0 || id >= TXL_ID_LIMIT) ? 1u : id;
}

int txl_prune_select(uint32_t *keys, int n, int keep, uint32_t cur_id)
{
    int w = 0;
    int remaining = n;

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

    for (int i = 0; i < n && remaining > keep; i++)
    {
        if (cur_id != 0 && keys[i] / 100u == cur_id)
        {
            continue; /* the boot being written is never a victim */
        }

        keys[w++] = keys[i]; /* w <= i: in place */
        remaining--;
    }

    return w;
}

bool txl_rotate_needed(uint32_t size, uint32_t add, uint32_t cap)
{
    return size > 0 && (uint64_t)size + add > cap;
}
