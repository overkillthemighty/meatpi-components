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
 * @file ble_manager_central_force.c
 * @brief The central's forced end, the pure decisions (2026-12-30): which event
 *        a link ends with, which slot a forced end may touch, and what the
 *        caller does with the host task's answer. No NimBLE here (host-tested).
 */
#include "ble_manager_central_private.h"

blm_force_ev_t blm_cen_force_event(uint8_t state, uint8_t cause, int status)
{
    blm_force_ev_t e = { .kind = BLE_MANAGER_CEV_FAILED, .status = cause != 0 ? cause : status };

    if (state == BLM_CL_UP)
    {
        e.kind = BLE_MANAGER_CEV_DOWN;      /* UP was delivered: the link ends */
    }
    else if (e.status == 0)
    {
        e.status = BLE_MANAGER_CERR_DISCONNECTED;
    }

    return e;
}

bool blm_cen_force_gen_ok(bool by_gen, uint8_t want, uint8_t have)
{
    return !by_gen || want == have;
}

blm_force_act_t blm_cen_force_act(blm_run_t r, unsigned tries)
{
    switch (r)
    {
        case BLM_RUN_NEVER:
            return BLM_FORCE_INLINE;

        case BLM_RUN_BUSY:
            return tries < BLM_FORCE_TRIES ? BLM_FORCE_RETRY : BLM_FORCE_GIVE_UP;

        default:
            return BLM_FORCE_DONE;          /* DONE, or WEDGED (logged by the caller) */
    }
}
