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
 * @file tx_log_core.h
 * @brief The pure parts of the transmit log (no IDF deps, host tested):
 *        line assembly from UART chunks, line / CAN frame formatting, the
 *        text ring with absolute cursors, the file naming / pruning rules.
 *
 *        2026-12-07 (private build): everything the firmware puts toward
 *        the vehicle, one line each: `uptime_ms,epoch_ms,task,kind,payload`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define TXL_PAYLOAD_MAX 96   /* chars of a chip command kept per line      */
#define TXL_TASK_MAX    12   /* chars of the task name kept                */
#define TXL_LINE_MAX    256  /* a whole formatted line incl. newline, NUL  */

/* ---- chip line assembly ---------------------------------------------------- */

/** One finished line: when its first byte was written, who wrote it. */
typedef void (*txl_line_cb_t)(void *ctx, uint32_t uptime_ms, const char *task,
                              const char *payload);

typedef struct
{
    char     buf[TXL_PAYLOAD_MAX + 4]; /* escaped text, then "..." if cut */
    size_t   len;
    bool     cut;
    uint32_t t_ms;                     /* first byte of the pending line  */
    char     task[TXL_TASK_MAX + 1];
} txl_asm_t;

void txl_asm_init(txl_asm_t *a);

/** True while bytes wait for their CR/LF. */
bool txl_asm_pending(const txl_asm_t *a);

/** Feed bytes written by @p task at @p now_ms. CR or LF ends a line (empty
 *  lines are not reported, so CRLF is one end). Printable ASCII is kept,
 *  anything else becomes \xNN; a line past TXL_PAYLOAD_MAX is cut and ends
 *  with "...". Bytes of another task than the pending line's report that
 *  line first. */
void txl_asm_feed(txl_asm_t *a, uint32_t now_ms, const char *task,
                  const uint8_t *data, size_t len, txl_line_cb_t cb, void *ctx);

/** The line a lone space (the chip's monitor stop: SPACE, never CR) is
 *  reported as when nothing is pending. */
#define TXL_MONITOR_STOP "<space: monitor stop>"

/** Report the pending line (if any) as it stands. */
void txl_asm_flush(txl_asm_t *a, txl_line_cb_t cb, void *ctx);

/* ---- formatting --------------------------------------------------------------- */

/** "7E4 8 02 01 0C 00 00 00 00 00": id, dlc, data bytes. Extended ids are 8
 *  hex digits with an 'x' suffix (10240097x), a remote frame has an 'r' suffix
 *  on the id and no data (7E4r 2). A dlc above 8 is shown as 8. */
size_t txl_fmt_can(char *out, size_t cap, uint32_t id, bool ext, bool rtr,
                   uint8_t dlc, const uint8_t *data);

/** Decimal text of @p v into @p out (NUL-terminated, 21 bytes at most);
 *  returns the length. No printf: the hooks run on every sender's stack. */
size_t txl_fmt_u64(char *out, uint64_t v);

/** One whole line with '\n'. epoch_ms < 0 = clock not valid (empty field).
 *  The task is cut to TXL_TASK_MAX with ',' and control chars turned to '_';
 *  the payload is cut to fit. Returns the length (without NUL). */
size_t txl_fmt_line(char *out, size_t cap, uint32_t uptime_ms,
                    int64_t epoch_ms, const char *task, const char *kind,
                    const char *payload);

/** The uptime_ms field of a line (0 when it does not start with digits). */
uint32_t txl_line_uptime(const char *line);

/** Copy to @p out the lines of @p in whose uptime is >= @p since_ms.
 *  Returns the bytes written (<= len). */
size_t txl_filter_since(const char *in, size_t len, uint32_t since_ms,
                        char *out);

/* ---- the text ring ---------------------------------------------------------------- */

typedef struct
{
    char    *buf;
    uint32_t size;
    uint64_t end;    /* absolute offset one past the newest byte          */
    uint64_t start;  /* absolute offset of the oldest whole line          */
    uint32_t dropped_lines; /* lines pushed out by newer ones             */
    uint64_t watch;  /* the writer's cursor: lines before it are on the card */
    uint32_t lost_lines;    /* dropped while still unread by the writer   */
} txl_ring_t;

/** Lines pushed out before the writer (r->watch) had them, since the last
 *  call; the counter is cleared. */
uint32_t txl_ring_take_lost(txl_ring_t *r);

void txl_ring_init(txl_ring_t *r, char *buf, uint32_t size);

/** Append one whole line (must end in '\n'; longer than the ring is refused).
 *  The oldest whole lines are dropped to make room. */
bool txl_ring_push(txl_ring_t *r, const char *line, size_t len);

/** Copy whole lines from *cursor (an absolute offset) into @p out, at most
 *  @p cap bytes, and advance it. A cursor behind the oldest line, or at 0,
 *  jumps to the oldest line. Returns the bytes copied. */
size_t txl_ring_read(const txl_ring_t *r, uint64_t *cursor, char *out,
                     size_t cap);

/** Bytes not yet read by @p cursor. */
uint64_t txl_ring_pending(const txl_ring_t *r, uint64_t cursor);

/* ---- files -------------------------------------------------------------------------- */

/** "tx_<boot 6 digits>_<part 2 digits>.csv". */
size_t txl_file_name(char *out, size_t cap, uint32_t boot, uint32_t part);

/** Parse such a name to its sort key (boot * 100 + part); false when the name
 *  is not one of ours. */
bool txl_file_key(const char *name, uint32_t *key);

/** Ids stay below this so id * 100 + part fits a uint32 key. */
#define TXL_ID_LIMIT 42949672u

/** The id of this boot's files. @p counter is what the card's next_id file
 *  said (0 = missing), @p max_id the highest id among the files found (0 =
 *  none): the larger of the counter and max_id + 1, never 0. */
uint32_t txl_choose_id(uint32_t counter, uint32_t max_id);

/** Which files to delete so at most @p keep remain: the oldest first (by
 *  key), NEVER one whose id (key / 100) is @p cur_id (0 = none is spared).
 *  @p keys is sorted in place; the victims are written to its front.
 *  Returns how many. */
int txl_prune_select(uint32_t *keys, int n, int keep, uint32_t cur_id);

/** True when appending @p add bytes to a file of @p size would pass @p cap
 *  (and the file already holds something: an empty file always takes it). */
bool txl_rotate_needed(uint32_t size, uint32_t add, uint32_t cap);

#ifdef __cplusplus
}
#endif
