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
 * @file usb_acm_claim_core.c
 * @brief PURE: the serial claim's gap and drop measures, made in the USB
 *        RX task as bytes arrive (never from the owner's own clock: bytes
 *        that waited in a queue must not look like a quiet line).
 *        Host-tested.
 */
#include "usb_acm_claim_core.h"

void usb_acm_gap_start(usb_acm_gap_t *g, uint32_t idle_ms, int64_t now_ms)
{
    g->idle_ms = (idle_ms > USB_ACM_IDLE_MAX_MS) ? USB_ACM_IDLE_MAX_MS : idle_ms;
    g->last_ms = now_ms;
    g->quiet_told = false;
    g->dropped = 0;
}

bool usb_acm_gap_bytes(usb_acm_gap_t *g, int64_t now_ms)
{
    bool gap = g->idle_ms != 0 && now_ms - g->last_ms >= (int64_t)g->idle_ms;

    g->last_ms = now_ms;
    g->quiet_told = false;
    return gap;
}

bool usb_acm_gap_quiet(usb_acm_gap_t *g, int64_t now_ms)
{
    if (g->idle_ms == 0 || g->quiet_told ||
        now_ms - g->last_ms < (int64_t)g->idle_ms)
    {
        return false;
    }

    g->quiet_told = true;
    return true;
}

void usb_acm_gap_taken(usb_acm_gap_t *g, size_t len, size_t taken)
{
    size_t lost = (taken < len) ? len - taken : 0;

    g->dropped = (lost > UINT32_MAX - g->dropped) ? UINT32_MAX
                                                  : g->dropped + (uint32_t)lost;
}

uint32_t usb_acm_gap_dropped(usb_acm_gap_t *g)
{
    uint32_t d = g->dropped;

    g->dropped = 0;
    return d;
}

uint32_t usb_acm_gap_poll_ms(const usb_acm_gap_t *g)
{
    uint32_t ms = (g->idle_ms == 0) ? 200u : g->idle_ms / 4u;

    return (ms < 10u) ? 10u : (ms > 200u) ? 200u : ms;
}

bool usb_acm_ids_ok(bool present, uint16_t vid, uint16_t pid,
                    uint16_t want_vid, uint16_t want_pid)
{
    if (want_vid == 0 && want_pid == 0)
    {
        return true;
    }

    return present && vid == want_vid && pid == want_pid;
}
