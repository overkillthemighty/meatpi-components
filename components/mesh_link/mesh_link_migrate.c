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
 * @file mesh_link_migrate.c
 * @brief mesh_link settings migration, v1 -> v2 (pure, cJSON only, 2026-12-10).
 */
#include "mesh_link_migrate.h"

#define ML_HEARTBEAT_MAX 600

static bool keyless(const cJSON *item)
{
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(item, "key");

    return !cJSON_IsString(k) || k->valuestring == NULL ||
           k->valuestring[0] == '\0';
}

bool ml_settings_migrate_doc(uint32_t from_version, cJSON *settings,
                             ml_dropped_fn dropped)
{
    if (!cJSON_IsObject(settings))
    {
        return false;
    }
    if (from_version >= ML_SETTINGS_VERSION)
    {
        return true;
    }

    cJSON *hb = cJSON_GetObjectItemCaseSensitive(settings, "heartbeat_s");

    if (cJSON_IsNumber(hb) && hb->valuedouble > ML_HEARTBEAT_MAX)
    {
        cJSON_SetNumberValue(hb, ML_HEARTBEAT_MAX);
    }

    const cJSON *rp = cJSON_GetObjectItemCaseSensitive(settings, "require_pki");
    cJSON *allow = cJSON_GetObjectItemCaseSensitive(settings, "allow");

    if (cJSON_IsFalse(rp) || !cJSON_IsArray(allow))
    {
        return true;                         /* keyless stays valid */
    }

    int i = 0;

    while (i < cJSON_GetArraySize(allow))
    {
        cJSON *item = cJSON_GetArrayItem(allow, i);

        if (cJSON_IsObject(item) && keyless(item))
        {
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(item, "name");

            if (dropped != NULL)
            {
                dropped(cJSON_IsString(nm) ? nm->valuestring : "?");
            }
            cJSON_DeleteItemFromArray(allow, i);
        }
        else
        {
            i++;
        }
    }
    return true;
}
