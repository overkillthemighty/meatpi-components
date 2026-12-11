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
 * @file mesh_link_chal.c
 * @brief Challenge codes for timed commands (pure, host-tested).
 */
#include "mesh_link_chal.h"

#include <stdio.h>
#include <string.h>

static bool in_hist(const ml_chal_t *c, uint32_t code)
{
    for (int i = 0; i < c->hist_n; i++)
    {
        if (c->hist[i] == code)
        {
            return true;
        }
    }
    return false;
}

/* a code not among the last 16: re-draw a few times, then step up from
 * the last draw (always ends: 16 entries against 10^6 codes) */
static uint32_t draw(const ml_chal_t *c, ml_rng_fn rng)
{
    uint32_t r = 0;

    for (int i = 0; i < 8; i++)
    {
        r = ((rng != NULL) ? rng() : 0) % ML_CHAL_MOD;
        if (!in_hist(c, r))
        {
            return r;
        }
    }
    while (in_hist(c, r))
    {
        r = (r + 1) % ML_CHAL_MOD;
    }
    return r;
}

bool ml_chal_locked(ml_chal_t *c, int64_t now_us)
{
    if (c->locked && now_us >= c->lock_until_us)
    {
        c->locked = false;
    }
    return c->locked;
}

bool ml_chal_pending(const ml_chal_t *c, const char *cmd, int64_t now_us)
{
    return c->active && now_us - c->issued_us <= ML_CHAL_TTL_US &&
           strcmp(c->cmd, cmd) == 0;
}

static bool gap_open(const ml_chal_t *c, int64_t now_us)
{
    return !c->replied || now_us - c->reply_us >= ML_CHAL_GAP_US;
}

ml_chal_res_t ml_chal_request(ml_chal_t *c, const char *cmd, const char *args,
                              int64_t now_us, ml_rng_fn rng, uint32_t *code)
{
    if (!gap_open(c, now_us))
    {
        return ML_CH_SILENT;
    }
    if (!ml_chal_pending(c, cmd, now_us) || strcmp(c->args, args) != 0)
    {
        c->code = draw(c, rng);
        c->hist[c->hist_next] = c->code;
        c->hist_next = (uint8_t)((c->hist_next + 1) % ML_CHAL_HIST);
        if (c->hist_n < ML_CHAL_HIST)
        {
            c->hist_n++;
        }
        c->active = true;
        c->issued_us = now_us;
        snprintf(c->cmd, sizeof(c->cmd), "%s", cmd);
        snprintf(c->args, sizeof(c->args), "%s", args);
    }
    c->replied = true;
    c->reply_us = now_us;
    *code = c->code;
    return ML_CH_OK;
}

static void lock_out(ml_chal_t *c, int64_t now_us)
{
    int64_t s = (int64_t)ML_CHAL_LOCK_S << c->level;

    if (s > ML_CHAL_LOCK_MAX_S)
    {
        s = ML_CHAL_LOCK_MAX_S;
    }
    c->locked = true;
    c->lock_until_us = now_us + s * 1000000;
    if (c->level < 8)
    {
        c->level++;
    }
    c->bad = 0;
}

ml_chal_res_t ml_chal_answer(ml_chal_t *c, const char *cmd, const char *args,
                             uint32_t value, int ndigits, int64_t now_us)
{
    if (ml_chal_pending(c, cmd, now_us) && ndigits == ML_CHAL_DIGITS &&
        c->code == value && strcmp(c->args, args) == 0)
    {
        c->active = false;
        c->replied = false;                  /* lock, code, answer, unlock */
        ml_chal_reset(c);
        return ML_CH_OK;
    }

    if (++c->bad >= ML_CHAL_BAD_MAX)
    {
        lock_out(c, now_us);
    }
    if (!gap_open(c, now_us))
    {
        return ML_CH_SILENT;
    }
    c->replied = true;
    c->reply_us = now_us;
    return ML_CH_BAD;
}

void ml_chal_reset(ml_chal_t *c)
{
    c->bad = 0;
    c->level = 0;
    c->locked = false;
}
