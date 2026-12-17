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
 * @file addon_sbuf.h
 * @brief The serial stream buffer of an add-on that holds the port
 *        (addon_sbuf.c, pure): the USB RX task writes, addon_run reads,
 *        no lock. Bytes come in segments: a segment starts at a gap, with
 *        bytes lost before it, or after the reader took everything, so
 *        each delivery's gap, dropped and t_ms are those of its first
 *        byte. Also the serial write rate. No IDF: host-tested.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ADDON_SBUF_SIZE     2048    /* bytes held, a power of 2          */
#define ADDON_SBUF_SEGS     32      /* segments held, a power of 2       */
#define ADDON_SERIAL_CHUNK  1024    /* bytes a delivery at most          */
#define ADDON_TX_PER_S      4096    /* bytes an add-on writes a second   */
#define ADDON_TX_MAX        512     /* bytes one write at most           */

typedef struct
{
    uint32_t start;                 /* its first byte (a running count)  */
    uint32_t dropped;               /* bytes lost before it              */
    int64_t  t_ms;                  /* its first byte's arrival          */
    bool     gap;                   /* a quiet line before it            */
    bool     marker;                /* a quiet line's marker: no bytes   */
} addon_sseg_t;

typedef struct
{
    uint8_t      data[ADDON_SBUF_SIZE];
    addon_sseg_t seg[ADDON_SBUF_SEGS];
    uint32_t     head;              /* bytes written (the writer's)      */
    uint32_t     tail;              /* bytes read (the reader's)         */
    uint32_t     seg_head;          /* segments made (the writer's)      */
    uint32_t     seg_tail;          /* segments done (the reader's)      */
    uint32_t     told;              /* segments whose start was given,
                                       the reader's                      */
    uint32_t     lost;              /* the writer's: drops not yet in a
                                       segment                           */
} addon_sbuf_t;

/** Empty (no writer and no reader at the time). */
void addon_sbuf_reset(addon_sbuf_t *b);

/**
 * The writer: @p len bytes arrived at @p t_ms (0: a quiet line, its
 * marker kept when @p gap), @p dropped lost before them. Never blocks.
 * @return the bytes kept; the rest are the caller's drops.
 */
size_t addon_sbuf_put(addon_sbuf_t *b, const uint8_t *data, size_t len,
                      bool gap, uint32_t dropped, int64_t t_ms);

/**
 * The reader: the next delivery, @p max bytes at most and never across a
 * segment, into @p out. @p gap, @p dropped and @p t_ms belong to its
 * first byte (false, 0 and the segment's start time past it).
 * @return the bytes given (0 for a quiet line's marker), or -1: nothing.
 */
int addon_sbuf_get(addon_sbuf_t *b, uint8_t *out, size_t max, bool *gap,
                   uint32_t *dropped, int64_t *t_ms);

/** Whether the reader has something to take. */
bool addon_sbuf_pending(const addon_sbuf_t *b);

/* ---- the write rate: ADDON_TX_PER_S, a burst of as much ---------------- */

typedef struct
{
    int64_t  last_ms;               /* 0: never used                     */
    uint32_t tokens;                /* bytes                             */
} addon_txrate_t;

/** @p len bytes may be written at @p now_ms (and are taken). */
bool addon_txrate_take(addon_txrate_t *r, int64_t now_ms, size_t len);

/** @p unused of the bytes taken were not written after all. */
void addon_txrate_give(addon_txrate_t *r, size_t unused);
