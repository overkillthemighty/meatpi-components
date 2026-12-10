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

bool ml_chal_request(ml_chal_t *c, const char *cmd, const char *args,
                     int64_t now_us, ml_rng_fn rng, uint16_t *code)
{
    if (c->issued && now_us - c->issued_us < ML_CHAL_GAP_US)
    {
        return false;
    }

    uint32_t r = (rng != NULL) ? rng() : 0;

    memset(c, 0, sizeof(*c));
    c->active = true;
    c->issued = true;
    c->issued_us = now_us;
    c->code = (uint16_t)(r % 10000u);
    snprintf(c->cmd, sizeof(c->cmd), "%s", cmd);
    snprintf(c->args, sizeof(c->args), "%s", args);
    *code = c->code;
    return true;
}

bool ml_chal_answer(ml_chal_t *c, const char *cmd, const char *args,
                    uint16_t code, int64_t now_us)
{
    bool ok = c->active && now_us - c->issued_us <= ML_CHAL_TTL_US &&
              c->code == code && strcmp(c->cmd, cmd) == 0 &&
              strcmp(c->args, args) == 0;

    c->active = false;                       /* right or wrong: used up */
    if (ok)
    {
        c->issued = false;   /* a person finished one command: the next
                              * request gets its code at once (2026-12-10) */
    }
    return ok;
}
