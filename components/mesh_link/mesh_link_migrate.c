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
#include <string.h>

#include "mesh_link_auth.h"
#include "mesh_link_migrate.h"

#define ML_HEARTBEAT_MAX 600
#define ML_PORT_ATAK     257   /* refused as report_port since v2 */

/* "last" and node-id-shaped names: refused since 02b493b, still v1 */
static bool reserved(const cJSON *item)
{
    const cJSON *nm = cJSON_GetObjectItemCaseSensitive(item, "name");
    uint32_t scratch = 0;

    return cJSON_IsString(nm) && nm->valuestring != NULL &&
           (strcmp(nm->valuestring, "last") == 0 ||
            ml_parse_node(nm->valuestring, &scratch));
}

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

    cJSON *port = cJSON_GetObjectItemCaseSensitive(settings, "report_port");

    if (cJSON_IsNumber(port) && port->valuedouble == ML_PORT_ATAK)
    {
        cJSON_SetNumberValue(port, 256);     /* the default, PRIVATE_APP */
    }

    const cJSON *rp = cJSON_GetObjectItemCaseSensitive(settings, "require_pki");
    cJSON *allow = cJSON_GetObjectItemCaseSensitive(settings, "allow");
    bool need_key = !cJSON_IsFalse(rp);      /* absent = default true */

    if (!cJSON_IsArray(allow))
    {
        return true;
    }

    int i = 0;

    while (i < cJSON_GetArraySize(allow))
    {
        cJSON *item = cJSON_GetArrayItem(allow, i);
        const char *why = NULL;

        if (cJSON_IsObject(item) && reserved(item))
        {
            why = "a reserved name (\"last\" or a node id)";
        }
        else if (cJSON_IsObject(item) && need_key && keyless(item))
        {
            why = "no key while require_pki is on";
        }
        if (why != NULL)
        {
            const cJSON *nm = cJSON_GetObjectItemCaseSensitive(item, "name");

            if (dropped != NULL)
            {
                dropped(cJSON_IsString(nm) ? nm->valuestring : "?", why);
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
