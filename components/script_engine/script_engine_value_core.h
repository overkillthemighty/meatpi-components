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

/** @file script_engine_value_core.h  setvalue() and value_age_s() rules (pure, 2026-12-16). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define SE_SETVALUE_TTL_DEFAULT 300 /* seconds, when the script gives none */

/** The ttl_s argument of setvalue(name, value[, unit[, ttl_s]]) as seconds:
 *  0 = never expires; above 86400 autopid clamps it. NULL when valid
 *  (@p out set), otherwise the refusal sentence. */
const char *se_setvalue_ttl_check(long long ttl, uint32_t *out);

/** The name behind the "autopid." prefix of @p full (2026-12-16), for
 *  value_age_s(): a pointer into @p full, or NULL when there is no such
 *  prefix (it is case-sensitive) or nothing behind it. */
const char *se_autopid_name(const char *full);

/** The age of a value in seconds, for value_age_s() (2026-12-16): the time
 *  since @p ts_us at @p now_us, cut to whole milliseconds. A stamp in the
 *  future (the clocks of two reads) reads as 0. False when @p ts_us is 0
 *  or less (never sampled). */
bool se_value_age_s(int64_t ts_us, int64_t now_us, double *out);

/* The rate of setvalue() (2026-12-30): 64 calls in a window of 1000 ms, all
   scripts together (64 = the most script values there can be, so one pass
   over every name fits), so a loop cannot flood autopid's table lock, sink
   and event queue. The window opens at its first call. */
#define SE_SETVALUE_RATE_MAX        64
#define SE_SETVALUE_RATE_WINDOW_MS  1000

typedef struct
{
    uint32_t start_ms;
    uint16_t n;
    bool     open;
    bool     warned; /* the window's refusal line was given */
} se_setvalue_rate_t;

/** True and counted when a call at @p now_ms is within the rate. When it is
 *  not, false, and *@p warn is true for the first refusal of the window only
 *  (the caller logs one line, not one per call). */
bool se_setvalue_rate_ok(se_setvalue_rate_t *st, uint32_t now_ms, bool *warn);

/** "setvalue(<name>): too many calls (64 a second)". */
void se_setvalue_limit_warning(const char *name, char *out, size_t len);
