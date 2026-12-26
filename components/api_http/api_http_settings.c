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
 * @file api_http_settings.c
 * @brief The `defaulted` list of `PUT /api/settings/{name}`: the keys a
 *        body left out that took their defaults (a PUT replaces the whole
 *        section), so a partial save is seen instead of silent.
 */
#include <stdio.h>

#include "esp_log.h"

#include "settings_manager.h"

#include "api_http_private.h"

static const char *TAG = "api_http";

cJSON *api_settings_defaulted(const char *name, cJSON *before,
                              const cJSON *in)
{
    cJSON *after = NULL;
    cJSON *list = NULL;

    if (in != NULL && settings_manager_get(name, &after) == ESP_OK)
    {
        list = api_util_defaulted_keys(before, in, after);
    }

    if (list != NULL)
    {
        char msg[160] = "";
        size_t used = 0;
        const cJSON *k;

        cJSON_ArrayForEach(k, list)
        {
            if (used < sizeof(msg))
            {
                used += (size_t)snprintf(msg + used, sizeof(msg) - used, "%s%s",
                                         used > 0 ? ", " : "", k->valuestring);
            }
        }

        ESP_LOGW(TAG, "settings '%s': the PUT did not include %s, so they were "
                 "reset to their defaults (a PUT replaces the whole section)",
                 name, msg);
    }

    cJSON_Delete(after);
    cJSON_Delete(before);
    return list;
}
