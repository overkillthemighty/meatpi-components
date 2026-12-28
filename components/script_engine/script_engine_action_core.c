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
        snprintf(out, len, "action(%s): no such action", name);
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
