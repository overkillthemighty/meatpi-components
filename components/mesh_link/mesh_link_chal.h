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
 * 2026-12-10 (research fork). A timed word sent without a time is answered
 * with a 6-digit code; the word with that code appended runs. A code is
 * valid 120 s, single use, bound to (sender, word, args).
 *
 * Threat model: every PKI DM of the owner can be captured and replayed
 * (packet ids are in the clear, the seen ring evicts), so each rule here
 * bounds what a replay buys:
 *  - 6 digits, never one of the sender's last 16 codes: a guess is 1 in 10^6;
 *  - 3 consecutive bad answers lock the challenge path for the sender
 *    (10 min, doubling per lockout, cap 24 h); RAM only, a reboot clears it;
 *  - a bad answer does not spend the pending code (a replayed old answer
 *    cannot burn the owner's live code), it counts toward the lockout;
 *  - a request while the same code is pending re-sends that code;
 *  - every reply (code, re-sent code, bad_code) is at most one per 20 s per
 *    sender; an accepted answer clears that gap (lock, code, answer, unlock);
 *  - the epoch path is not affected by the lockout, and an accepted epoch
 *    command resets it.
 * The clock is a monotonic microsecond counter, never the wall clock.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#define ML_CHAL_CMD_MAX    16                     /* = ML_WORD_MAX       */
#define ML_CHAL_ARGS_MAX   48                     /* = ML_ARGS_MAX       */
#define ML_CHAL_DIGITS     6
#define ML_CHAL_MOD        1000000u
#define ML_CHAL_HIST       16
#define ML_CHAL_TTL_S      120
#define ML_CHAL_GAP_S      20
#define ML_CHAL_BAD_MAX    3
#define ML_CHAL_LOCK_S     (10 * 60)
#define ML_CHAL_LOCK_MAX_S (24 * 3600)
#define ML_CHAL_TTL_US     ((int64_t)ML_CHAL_TTL_S * 1000000)
#define ML_CHAL_GAP_US     ((int64_t)ML_CHAL_GAP_S * 1000000)

/** Random numbers, injected (esp_random on target, a script in tests). */
typedef uint32_t (*ml_rng_fn)(void);

typedef struct
{
    bool     active;                 /* a code is pending                  */
    bool     replied;                /* reply_us is meaningful             */
    bool     locked;                 /* lock_until_us is meaningful        */
    int64_t  issued_us;              /* when the pending code was issued   */
    int64_t  reply_us;               /* the last reply on the challenge path */
    int64_t  lock_until_us;
    uint32_t code;                   /* 0..999999                          */
    uint8_t  bad;                    /* consecutive bad answers            */
    uint8_t  level;                  /* lockouts since the last success    */
    uint8_t  hist_n;
    uint8_t  hist_next;
    uint32_t hist[ML_CHAL_HIST];     /* the last codes issued              */
    char     cmd[ML_CHAL_CMD_MAX];
    char     args[ML_CHAL_ARGS_MAX];
} ml_chal_t;

typedef enum
{
    ML_CH_OK = 0,        /* request: *code to send. answer: accepted      */
    ML_CH_BAD,           /* answer refused: reply allowed                 */
    ML_CH_SILENT,        /* inside the 20 s reply gap: say nothing        */
} ml_chal_res_t;

/** Locked out right now? (Also ends an elapsed lockout.) */
bool ml_chal_locked(ml_chal_t *c, int64_t now_us);

/** A code for `cmd` is pending (unexpired, unused). */
bool ml_chal_pending(const ml_chal_t *c, const char *cmd, int64_t now_us);

/** OK: the code to send is in *code: a new one, or the pending one again
 *  (same word and args). SILENT: a reply went out less than 20 s ago. */
ml_chal_res_t ml_chal_request(ml_chal_t *c, const char *cmd, const char *args,
                              int64_t now_us, ml_rng_fn rng, uint32_t *code);

/** `value` is the typed number, `ndigits` its length. OK: it is the pending
 *  code for this word and args: consumed, bad counter and gap cleared.
 *  Otherwise the bad counter grows (3 = lockout) and the pending code stays;
 *  BAD, or SILENT inside the reply gap. */
ml_chal_res_t ml_chal_answer(ml_chal_t *c, const char *cmd, const char *args,
                             uint32_t value, int ndigits, int64_t now_us);

/** An epoch-path command was accepted: forget bad answers and lockouts. */
void ml_chal_reset(ml_chal_t *c);
