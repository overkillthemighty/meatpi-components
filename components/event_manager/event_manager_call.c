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
 * @file event_manager_call.c
 * @brief event_manager_call_action(): run an action from another task
 *        (2026-12-28), for the script engine's action() and any component
 *        that must start an action outside a rule.
 *
 * Thread-safety of the lookup: em_find_action() reads s_actions[] and
 * s_n_actions with no lock. Both are written by event_manager_register_
 * action() at boot only (the array is fixed, never moved or freed); the
 * count is raised after the entry is written (release) and read first
 * (acquire), so a caller reads whole entries even during a registration.
 *
 * The counters `fired`/`action_errors` are not touched: they belong to the
 * dispatcher and its workers (stat_bump is private to event_manager.c).
 */
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#include "event_manager_private.h"

esp_err_t event_manager_call_action(const char *name, const cJSON *with)
{
    if (name == NULL || (with != NULL && !cJSON_IsObject(with)))
    {
        return ESP_ERR_INVALID_ARG;
    }

    const em_action_t *action = em_find_action(name);

    if (action == NULL)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (!action->any_task)
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    /* an empty trigger, never NULL: some actions read the event */
    em_event_t empty = { 0 };
    cJSON *none = NULL;

    snprintf(empty.source, sizeof(empty.source), "script");

    if (with == NULL)
    {
        none = cJSON_CreateObject();

        if (none == NULL)
        {
            return ESP_ERR_NO_MEM;
        }

        with = none;
    }

    esp_err_t err = action->run(with, &empty);

    cJSON_Delete(none);
    return err;
}
