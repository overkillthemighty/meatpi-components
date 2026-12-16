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
 * @file ha_webhooks_gone.c
 * @brief PURE (host-tested): the keys a `changed` push sends as null
 *        because they were in the previous build and are not in this one
 *        (2026-12-16). A value that went away is a change: an AutoPID
 *        value a script stopped refreshing expires, and Home Assistant
 *        shows the sensor as unknown instead of the last number.
 */
#include <stddef.h>

#include "cJSON.h"

#include "ha_webhooks_private.h"

int hw_diff_add_gone(cJSON *out, const cJSON *curr, const cJSON *prev)
{
    if (out == NULL || prev == NULL || !cJSON_IsObject(prev))
    {
        return 0;
    }

    int n = 0;
    const cJSON *it = NULL;

    cJSON_ArrayForEach(it, prev)
    {
        const char *key = it->string;

        if (key == NULL || cJSON_IsNull(it) ||
            (curr != NULL && cJSON_GetObjectItemCaseSensitive(curr, key) != NULL) ||
            cJSON_GetObjectItemCaseSensitive(out, key) != NULL)
        {
            continue; /* still there, already null, or already in the diff */
        }

        if (cJSON_AddNullToObject(out, key) != NULL)
        {
            n++;
        }
    }

    return n;
}

int hw_gone_after_full(cJSON *curr, const char *base)
{
    if (base == NULL || curr == NULL)
    {
        return 0;
    }

    cJSON *prev = cJSON_Parse(base);
    int n = hw_diff_add_gone(curr, curr, prev);

    cJSON_Delete(prev);
    return n;
}
