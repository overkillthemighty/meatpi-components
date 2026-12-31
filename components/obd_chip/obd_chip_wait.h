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
 * @file obd_chip_wait.h
 * @brief PURE (2026-12-30): the arithmetic of a claim's wait. Header only,
 *        host-tested (test_claim_wait.c). Kept out of obd_chip_private.h,
 *        which is at the 700-line limit.
 *
 * Two faults of the claim loop are fixed here:
 *  - a wait of portMAX_DELAY ticks was multiplied by portTICK_PERIOD_MS in
 *    32 bits and wrapped to a few ticks: obd_chip_claim_monitor_yielding(
 *    portMAX_DELAY) timed out at once. It now means for ever;
 *  - the deadline was an absolute tick (`xTaskGetTickCount() >= deadline`),
 *    which is wrong around the tick counter's wrap (49.7 days at 1 kHz). The
 *    elapsed ticks are compared instead.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "freertos/FreeRTOS.h"

/** The claim loop's "no timeout" (milliseconds). */
#define OBD_WAIT_FOREVER_MS UINT32_MAX

/** A wait of @p ticks as milliseconds: portMAX_DELAY is OBD_WAIT_FOREVER_MS,
 *  any other value is cut one short of it (never overflows). */
static inline uint32_t obd_ticks_to_ms(TickType_t ticks)
{
    uint64_t ms = (uint64_t)ticks * portTICK_PERIOD_MS;

    if (ticks == portMAX_DELAY)
    {
        return OBD_WAIT_FOREVER_MS;
    }

    return (ms >= OBD_WAIT_FOREVER_MS) ? OBD_WAIT_FOREVER_MS - 1
                                       : (uint32_t)ms;
}

/** @p ms as ticks (rounded down, as pdMS_TO_TICKS), at most half the tick
 *  counter's range, so that obd_wait_over() reads it right. */
static inline TickType_t obd_ms_to_span(uint32_t ms)
{
    uint64_t t = (uint64_t)ms * configTICK_RATE_HZ / 1000u;
    TickType_t cap = (TickType_t)(portMAX_DELAY / 2);

    return (t > cap) ? cap : (TickType_t)t;
}

/** A wait of @p span ticks that began at tick @p start is over at @p now.
 *  The elapsed ticks are compared (unsigned, modulo the counter), so a wrap
 *  of the counter in between does not matter as long as the wait is under
 *  half the range, which obd_ms_to_span() sees to. */
static inline bool obd_wait_over(TickType_t start, TickType_t now,
                                 TickType_t span)
{
    return (TickType_t)(now - start) >= span;
}
