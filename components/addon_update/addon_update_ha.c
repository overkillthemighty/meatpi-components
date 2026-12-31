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
 * @file addon_update_ha.c
 * @brief What the Home Assistant push says of add-on updates (2026-12-30):
 *        whether any installed add-on has an update to install, how many,
 *        and their ids and versions. RAM only (the status builder reads
 *        addon_manager's list and this component's state, never the flash
 *        or the network), so it may run on the poster task.
 */
#include "addon_update_private.h"

#include <string.h>

#include "esp_attr.h"

bool addon_update_ha_summary(bool *available, int *count, char *names, size_t cap)
{
    /* the status is 10 KB: PSRAM, never a stack frame. Its one caller is the
       HA poster task. */
    static addon_update_status_t st EXT_RAM_BSS_ATTR;
    const char *ids[ADDON_MAX];
    const char *versions[ADDON_MAX];
    size_t n = 0;

    if (available == NULL || count == NULL || names == NULL || cap == 0)
    {
        return false;
    }

    *available = false;
    *count = 0;
    names[0] = '\0';

    if (!ADU->inited || adu_status_build(&st) != ESP_OK)
    {
        return false;
    }

    if (!st.enabled)
    {
        return true;                    /* off: false / 0 / "" */
    }

    for (size_t i = 0; i < st.n_installed && n < ADDON_MAX; i++)
    {
        const addon_update_item_t *it = &st.installed[i];

        if (it->available && it->installable)
        {
            ids[n] = it->id;
            versions[n] = it->latest_version;
            n++;
        }
    }

    *available = n > 0;
    *count = (int)n;
    adu_ha_names(ids, versions, n, names, cap);
    return true;
}
