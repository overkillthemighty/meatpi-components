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
 * @file addon_ble_disc_core.c
 * @brief PURE: the words of a characteristic's GATT properties and the grouping
 *        of a discovery's flat entries into services with characteristics
 *        (2026-12-31, `ble.services`). Host-tested.
 */
#include "addon_ble_disc.h"

size_t addon_disc_props_words(uint8_t props, const char *out[8])
{
    static const char *const WORDS[8] =
    {
        "broadcast", "read", "write_no_response", "write",
        "notify", "indicate", "signed_write", "extended",
    };
    size_t n = 0;

    for (unsigned b = 0; b < 8; b++)
    {
        if ((props & (1u << b)) != 0)
        {
            out[n++] = WORDS[b];
        }
    }

    return n;
}

bool addon_disc_next(const addon_disc_entry_t *e, size_t n, size_t *pos,
                     addon_disc_group_t *out)
{
    size_t i = *pos;

    while (i < n && e[i].kind != ADDON_DISC_SVC)
    {
        i++;                            /* a characteristic with no service before it */
    }

    if (i >= n)
    {
        *pos = n;
        return false;
    }

    out->svc = &e[i++];
    out->chr = (i < n && e[i].kind != ADDON_DISC_SVC) ? &e[i] : NULL;
    out->nchr = 0;

    while (i < n && e[i].kind != ADDON_DISC_SVC)
    {
        out->nchr++;
        i++;
    }

    *pos = i;
    return true;
}
