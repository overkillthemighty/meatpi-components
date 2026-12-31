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
 * @file test_fixture.c
 * @brief The shared list, the parse helper and addon_manager's package cap
 *        (the real function is in the install code, which needs a file
 *        system: the test lends the same number).
 */
#include "test_fixture.h"

#include <string.h>

#include "addon_wca.h"

adu_list_t g_list;

size_t addon_manager_package_max(void)
{
    return ADDON_WCA_MAX;
}

adu_parse_rc_t parse_list(const char *json)
{
    char why[64];

    return adu_list_parse(json, strlen(json), "wican_pro", &g_list, why, sizeof(why));
}

const adu_release_t *find_rel(const char *id, const char *version)
{
    const adu_addon_t *a = adu_list_find(&g_list, id);

    for (size_t i = 0; a != NULL && i < a->n; i++)
    {
        const adu_release_t *r = adu_list_release(&g_list, a, i);

        if (strcmp(r->version, version) == 0)
        {
            return r;
        }
    }

    return NULL;
}
