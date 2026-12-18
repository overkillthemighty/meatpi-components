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
 * @file settings_manager_stored.c
 * @brief The stored sections as a transport sees them (2026-12-18): which
 *        are on the settings filesystem, registered or not, and the
 *        removal of one. A section nothing registers is kept on purpose;
 *        until now nothing could list it or remove it (an add-on's
 *        settings stayed behind its deleted files).
 */
#include <string.h>

#include "settings_manager_private.h"

#define SM_NAME_LIMIT 32 /* = SM_NAME_MAX of settings_manager.c */

size_t settings_manager_stored_list(const char *prefix, settings_stored_t *out,
                                    size_t max)
{
    return sm_storage_list(prefix, out, max);
}

static bool name_ok(const char *name)
{
    size_t len = (name != NULL) ? strlen(name) : 0;

    if (len == 0 || len > SM_NAME_LIMIT)
    {
        return false;
    }

    for (size_t i = 0; i < len; i++)
    {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            return false;
        }
    }

    return true;
}

esp_err_t settings_manager_stored_remove(const char *name)
{
    if (!name_ok(name))
    {
        return ESP_ERR_INVALID_ARG;
    }

    sm_lock();

    esp_err_t err = sm_storage_remove(name);
    sm_entry_t *e = sm_find_entry(name);

    if (e != NULL && (err == ESP_OK || err == ESP_ERR_NOT_FOUND))
    {
        /* the component is registered: what it shows is the defaults now,
           what it ran with at boot is left (a reboot is then pending) */
        cJSON *defs = sm_build_defaults(e);

        if (defs != NULL)
        {
            cJSON_Delete(e->current);
            e->current = defs;
        }

        e->persisted_clean = false;
    }

    sm_unlock();
    return err;
}
