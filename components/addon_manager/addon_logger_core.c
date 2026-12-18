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
 * @file addon_logger_core.c
 * @brief PURE: the `logger` permission's rules (2026-12-18): the name an
 *        add-on writes under, the 16 names it may take, and the 20 writes
 *        per 10 s it may make. Host-tested.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

bool addon_logger_name_ok(const char *name)
{
    if (name == NULL || name[0] == '\0')
    {
        return false;
    }

    size_t n = 0;

    for (; name[n] != '\0'; n++)
    {
        char c = name[n];

        if (n >= ADDON_LOGGER_NAME_LEN - 1 ||
            !((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            return false;
        }
    }

    return true;
}

static bool name_taken(const addon_logger_t *l, const char *name)
{
    for (uint8_t i = 0; i < l->n; i++)
    {
        if (strcmp(l->name[i], name) == 0)
        {
            return true;
        }
    }

    return false;
}

addon_logger_verdict_t addon_logger_admit(addon_logger_t *l, const char *name,
                                          int64_t now_ms)
{
    bool known = name_taken(l, name);

    if (!known && l->n >= ADDON_LOGGER_NAMES_MAX)
    {
        return ADDON_LOGGER_NAMES;
    }

    if (l->window_ms == 0 || now_ms < l->window_ms ||
        now_ms - l->window_ms >= ADDON_LOGGER_WINDOW_MS)
    {
        l->window_ms = (now_ms != 0) ? now_ms : 1;
        l->in_window = 0;
    }

    if (l->in_window >= ADDON_LOGGER_RATE_MAX)
    {
        return ADDON_LOGGER_RATE;
    }

    if (!known)
    {
        snprintf(l->name[l->n++], ADDON_LOGGER_NAME_LEN, "%s", name);
    }

    l->in_window++;
    return ADDON_LOGGER_OK;
}

const char *addon_logger_reason(addon_logger_verdict_t v)
{
    return (v == ADDON_LOGGER_NAMES) ? "names"
         : (v == ADDON_LOGGER_RATE) ? "rate" : "";
}
