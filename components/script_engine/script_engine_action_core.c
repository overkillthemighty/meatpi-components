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
 * @file script_engine_action_core.c
 * @brief The warning line of action() (2026-12-28), pure so the host suite
 *        checks the three exact sentences.
 */
#include <stdbool.h>
#include <stdio.h>

#include "esp_err.h"

#include "script_engine_action_core.h"

void se_action_warning(const char *name, esp_err_t err, char *out, size_t len)
{
    if (out == NULL || len == 0)
    {
        return;
    }

    if (err == ESP_ERR_NOT_FOUND)
    {
        /* an add-on's action says this too until its on_action() ran */
        snprintf(out, len, "action(%s): no such action, or its add-on has no "
                 "handler for it", name);
    }
    else if (err == ESP_ERR_INVALID_STATE)
    {
        snprintf(out, len, "action(%s): its add-on is not running", name);
    }
    else if (err == ESP_ERR_NO_MEM)
    {
        snprintf(out, len, "action(%s): the action queue is full, or out of "
                 "memory", name);
    }
    else if (err == ESP_ERR_NOT_SUPPORTED)
    {
        snprintf(out, len, "action(%s): not callable from a script", name);
    }
    else
    {
        snprintf(out, len, "action(%s) failed (%s)", name, esp_err_to_name(err));
    }
}

void se_action_limit_warning(const char *name, char *out, size_t len)
{
    if (out != NULL && len > 0)
    {
        snprintf(out, len, "action(%s): too many calls (%d a second)", name,
                 SE_ACTION_RATE_MAX);
    }
}

bool se_action_rate_ok(se_action_rate_t *st, uint32_t now_ms)
{
    /* unsigned difference: a wrap of the millisecond counter is harmless */
    if (!st->open || (uint32_t)(now_ms - st->start_ms) >= SE_ACTION_RATE_WINDOW_MS)
    {
        st->open = true;
        st->start_ms = now_ms;
        st->n = 0;
    }

    if (st->n >= SE_ACTION_RATE_MAX)
    {
        return false;
    }

    st->n++;
    return true;
}
