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

#define US 1000000LL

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

bool ml_chal_take_gap(ml_chal_t *c, int64_t now_us)
{
    if (c->replied && now_us - c->reply_us < ML_CHAL_GAP_US)
    {
        return false;
    }
    c->replied = true;
    c->reply_us = now_us;
    return true;
}

bool ml_chal_locked(ml_chal_t *c, int64_t now_us)
{
    if (c->locked && now_us >= c->lock_until_us)
    {
        c->locked = false;
    }
    return c->locked;
}

uint32_t ml_chal_lock_minutes(const ml_chal_t *c, int64_t now_us)
{
    if (!c->locked || now_us >= c->lock_until_us)
    {
        return 0;
    }
    return (uint32_t)((c->lock_until_us - now_us + 60 * US - 1) / (60 * US));
}

bool ml_chal_lock_notice(ml_chal_t *c, int64_t now_us)
{
    if (c->notified || !ml_chal_take_gap(c, now_us))
    {
        return false;
    }
    c->notified = true;
    return true;
}

static ml_chal_slot_t *find_slot(ml_chal_t *c, const char *cmd)
{
    for (int i = 0; i < ML_CHAL_SLOTS; i++)
    {
        if (c->slot[i].used && strcmp(c->slot[i].cmd, cmd) == 0)
        {
            return &c->slot[i];
        }
    }
    return NULL;
}

static bool live(const ml_chal_slot_t *s, int64_t now_us)
{
    return s != NULL && s->used && now_us - s->issued_us <= ML_CHAL_TTL_US;
}

const char *ml_chal_pending_args(const ml_chal_t *c, const char *cmd,
                                 int64_t now_us)
{
    ml_chal_slot_t *s = find_slot((ml_chal_t *)c, cmd);

    return live(s, now_us) ? s->args : NULL;
}

/* the slot for a new code: a free one, else the least recently used
 * expired one, else the least recently used */
static ml_chal_slot_t *victim(ml_chal_t *c, int64_t now_us)
{
    ml_chal_slot_t *old = NULL;
    ml_chal_slot_t *lru = &c->slot[0];

    for (int i = 0; i < ML_CHAL_SLOTS; i++)
    {
        ml_chal_slot_t *s = &c->slot[i];

        if (!s->used)
        {
            return s;
        }
        if (!live(s, now_us) && (old == NULL || s->lru < old->lru))
        {
            old = s;
        }
        if (s->lru < lru->lru)
        {
            lru = s;
        }
    }
    return (old != NULL) ? old : lru;
}

ml_chal_res_t ml_chal_request(ml_chal_t *c, const char *cmd, const char *args,
                              int64_t now_us, ml_rng_fn rng, uint32_t *code)
{
    if (!ml_chal_take_gap(c, now_us))
    {
        return ML_CH_SILENT;
    }

    ml_chal_slot_t *s = find_slot(c, cmd);

    if (!live(s, now_us) || strcmp(s->args, args) != 0)
    {
        if (s == NULL)
        {
            s = victim(c, now_us);
        }
        s->code = draw(c, rng);
        c->hist[c->hist_next] = s->code;
        c->hist_next = (uint8_t)((c->hist_next + 1) % ML_CHAL_HIST);
        if (c->hist_n < ML_CHAL_HIST)
        {
            c->hist_n++;
        }
        s->used = true;
        s->seq = ++c->issued;
        s->issued_us = now_us;
        snprintf(s->cmd, sizeof(s->cmd), "%s", cmd);
        snprintf(s->args, sizeof(s->args), "%s", args);
    }
    s->lru = ++c->tick;
    *code = s->code;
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
    c->notified = false;
    c->lock_until_us = now_us + s * US;
    c->last_bad_us = c->lock_until_us;       /* the level decays from its end */
    if (c->level < ML_CHAL_LEVEL_MAX)
    {
        c->level++;
    }
    c->bad = 0;
}

/* one counted bad answer; the level first decays by one per 24 h since the
 * end of the sender's last lockout, else its last bad answer (and a counter
 * that old starts again) */
static void count_bad(ml_chal_t *c, int64_t now_us)
{
    if (c->has_bad)
    {
        int64_t steps = (now_us - c->last_bad_us) / (ML_CHAL_DECAY_S * US);

        if (steps > 0)
        {
            c->level = (steps >= c->level) ? 0 : (uint8_t)(c->level - steps);
            c->bad = 0;
        }
    }
    c->has_bad = true;
    c->last_bad_us = now_us;
    if (++c->bad >= ML_CHAL_BAD_MAX)
    {
        lock_out(c, now_us);
    }
}

ml_chal_res_t ml_chal_answer(ml_chal_t *c, const char *cmd, const char *args,
                             uint32_t value, int ndigits, int64_t now_us)
{
    ml_chal_slot_t *s = find_slot(c, cmd);

    if (live(s, now_us) && ndigits == ML_CHAL_DIGITS && s->code == value &&
        strcmp(s->args, args) == 0)
    {
        s->used = false;
        c->replied = false;                  /* lock, code, answer, unlock */
        ml_chal_reset(c);
        return ML_CH_OK;
    }
    if (ndigits == ML_CHAL_DIGITS)
    {
        count_bad(c, now_us);
    }
    return ml_chal_take_gap(c, now_us) ? ML_CH_BAD : ML_CH_SILENT;
}

ml_chal_res_t ml_chal_answer_bare(ml_chal_t *c, uint32_t value, char *cmd,
                                  char *args, int64_t now_us)
{
    ml_chal_slot_t *newest = NULL;

    for (int i = 0; i < ML_CHAL_SLOTS; i++)
    {
        if (live(&c->slot[i], now_us) &&
            (newest == NULL || c->slot[i].seq > newest->seq))
        {
            newest = &c->slot[i];
        }
    }
    if (newest != NULL && newest->code == value)
    {
        snprintf(cmd, ML_CHAL_CMD_MAX, "%s", newest->cmd);
        snprintf(args, ML_CHAL_ARGS_MAX, "%s", newest->args);
        newest->used = false;
        c->replied = false;                  /* paste, answer, next word */
        ml_chal_reset(c);
        return ML_CH_OK;
    }
    count_bad(c, now_us);
    return ml_chal_take_gap(c, now_us) ? ML_CH_BAD : ML_CH_SILENT;
}

void ml_chal_reset(ml_chal_t *c)
{
    c->bad = 0;
    c->locked = false;
}

bool ml_chal_open_run_ok(ml_chal_t *c, int64_t now_us)
{
    if (c->open_ran && now_us - c->open_us < ML_OPEN_GAP_US)
    {
        return false;
    }
    c->open_ran = true;
    c->open_us = now_us;
    return true;
}
