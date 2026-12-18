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
 * @file usb_acm_claim_core.h
 * @brief The pure half of the serial claim (usb_acm_claim_core.c): what
 *        the RX task measures for the claim's owner as bytes arrive: the
 *        quiet gap before them, a quiet line with nothing at all, and the
 *        bytes the owner could not take. No IDF: host-tested.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define USB_ACM_IDLE_MAX_MS 60000   /* the longest idle_ms of a claim     */

typedef struct
{
    uint32_t idle_ms;           /* 0: no gap marking                      */
    int64_t  last_ms;           /* the last byte's arrival (or the start) */
    bool     quiet_told;        /* this quiet period's marker was given   */
    uint32_t dropped;           /* not taken, not reported yet            */
} usb_acm_gap_t;

/** A claim (or a device under it) starts at @p now_ms. */
void usb_acm_gap_start(usb_acm_gap_t *g, uint32_t idle_ms, int64_t now_ms);

/** Bytes arrived at @p now_ms. true: @p idle_ms or more of quiet came
 *  before them. */
bool usb_acm_gap_bytes(usb_acm_gap_t *g, int64_t now_ms);

/** Nothing arrived by @p now_ms. true once per quiet period, when it
 *  reaches idle_ms: the owner hears of the quiet line without a timer. */
bool usb_acm_gap_quiet(usb_acm_gap_t *g, int64_t now_ms);

/** The owner took @p taken of @p len bytes: the rest is dropped, and
 *  reported with its next call. */
void usb_acm_gap_taken(usb_acm_gap_t *g, size_t len, size_t taken);

/** The drops to report with this call (then 0). */
uint32_t usb_acm_gap_dropped(usb_acm_gap_t *g);

/** A claim for @p want_vid : @p want_pid (both 0: any device, or none)
 *  may take the port while the device @p vid : @p pid is @p present. */
bool usb_acm_ids_ok(bool present, uint16_t vid, uint16_t pid,
                    uint16_t want_vid, uint16_t want_pid);

/** How long the RX task waits for bytes: a quarter of idle_ms, 10 to
 *  200 ms (200 without gap marking). */
uint32_t usb_acm_gap_poll_ms(const usb_acm_gap_t *g);
