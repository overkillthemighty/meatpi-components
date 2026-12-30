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
 * @file ble_manager_central_sync.c
 * @brief The pure rules of the central's two synchronisations (2026-12-30):
 *        the table of owner callbacks in flight (the barrier of end_owner
 *        waits for its own owner's only, however many run and whatever the
 *        slots they came from do meanwhile), and the state of the one call
 *        that runs on the host task (blm_cen_on_host): a call that never
 *        started can be taken back, one that started is waited for.
 */
#include <stdio.h>
#include <string.h>

#include "ble_manager_central_private.h"

/* ---- the callbacks in flight ----------------------------------------------------- */

void blm_cbt_init(blm_cbt_t *t)
{
    memset(t, 0, sizeof(*t));
}

bool blm_cbt_enter(blm_cbt_t *t, const char *owner)
{
    blm_cbt_ent_t *free_ent = NULL;

    for (size_t i = 0; i < BLM_CBT_MAX; i++)
    {
        if (t->e[i].n > 0 && strcmp(t->e[i].owner, owner) == 0)
        {
            t->e[i].n++;
            return true;
        }

        if (t->e[i].n == 0 && free_ent == NULL)
        {
            free_ent = &t->e[i];
        }
    }

    if (free_ent == NULL)
    {
        return false;               /* more owners at once than links ever give */
    }

    snprintf(free_ent->owner, sizeof(free_ent->owner), "%s", owner);
    free_ent->n = 1;
    return true;
}

void blm_cbt_leave(blm_cbt_t *t, const char *owner)
{
    for (size_t i = 0; i < BLM_CBT_MAX; i++)
    {
        if (t->e[i].n > 0 && strcmp(t->e[i].owner, owner) == 0)
        {
            t->e[i].n--;
            return;
        }
    }
}

unsigned blm_cbt_busy(const blm_cbt_t *t, const char *owner)
{
    unsigned n = 0;

    for (size_t i = 0; i < BLM_CBT_MAX; i++)
    {
        if (t->e[i].n > 0 && (owner == NULL || strcmp(t->e[i].owner, owner) == 0))
        {
            n += t->e[i].n;
        }
    }

    return n;
}

/* ---- the host-task call ----------------------------------------------------------- */

void blm_rpc_arm(blm_rpc_t *r)
{
    __atomic_store_n(&r->state, BLM_RPC_QUEUED, __ATOMIC_RELEASE);
}

bool blm_rpc_start(blm_rpc_t *r)
{
    int expect = BLM_RPC_QUEUED;

    return __atomic_compare_exchange_n(&r->state, &expect, BLM_RPC_RUNNING, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

void blm_rpc_finish(blm_rpc_t *r)
{
    __atomic_store_n(&r->state, BLM_RPC_DONE, __ATOMIC_RELEASE);
}

bool blm_rpc_take_back(blm_rpc_t *r)
{
    int expect = BLM_RPC_QUEUED;

    return __atomic_compare_exchange_n(&r->state, &expect, BLM_RPC_TAKEN, false,
                                       __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE);
}

blm_rpc_state_t blm_rpc_state(const blm_rpc_t *r)
{
    return (blm_rpc_state_t)__atomic_load_n(&r->state, __ATOMIC_ACQUIRE);
}
