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
 * @file mesh_link_chal.h
 * @brief Challenge codes for timed commands typed by a person (pure).
 *
 * 2026-12-10 (research fork). A timed command sent without a time is
 * answered with a 4-digit code; the same command with the code appended
 * runs it. A code is valid 120 s, single use, and bound to (sender, word,
 * args). One pending challenge per allowed sender; a new one replaces it.
 * A sender asking again within 20 s gets nothing, so a replayed captured
 * request cannot make the car transmit on demand. The clock is a monotonic
 * microsecond counter, never the wall clock.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define ML_CHAL_CMD_MAX   16                      /* = ML_WORD_MAX       */
#define ML_CHAL_ARGS_MAX  48                      /* = ML_ARGS_MAX       */
#define ML_CHAL_TTL_S     120
#define ML_CHAL_GAP_S     20
#define ML_CHAL_TTL_US    ((int64_t)ML_CHAL_TTL_S * 1000000)
#define ML_CHAL_GAP_US    ((int64_t)ML_CHAL_GAP_S * 1000000)

/** Random numbers, injected (esp_random on target, a script in tests). */
typedef uint32_t (*ml_rng_fn)(void);

typedef struct
{
    bool     active;                 /* a code is pending                  */
    bool     issued;                 /* issued_us is meaningful            */
    int64_t  issued_us;
    uint16_t code;                   /* 0..9999                            */
    char     cmd[ML_CHAL_CMD_MAX];
    char     args[ML_CHAL_ARGS_MAX];
} ml_chal_t;

/** true: a new code is in *code (the old one is replaced). false: asked
 *  again within ML_CHAL_GAP_S of the last issue, nothing changed. An
 *  accepted answer clears that window; a refused one does not. */
bool ml_chal_request(ml_chal_t *c, const char *cmd, const char *args,
                     int64_t now_us, ml_rng_fn rng, uint16_t *code);

/** true: `code` matches the pending, unexpired challenge for this word and
 *  args; it is consumed. false: refused, and any pending challenge is
 *  consumed too (one try per code). */
bool ml_chal_answer(ml_chal_t *c, const char *cmd, const char *args,
                    uint16_t code, int64_t now_us);
