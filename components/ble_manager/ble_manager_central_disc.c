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
 * @file ble_manager_central_disc.c
 * @brief The collector of the central's discovery (2026-12-31), pure and
 *        host-tested: the services found (at most 24) and then, service by
 *        service, the characteristics, into one list of at most 128 entries
 *        in the order service, its characteristics, next service. A cut sets
 *        `more`; it is set exactly when something that exists was left out.
 */
#include <string.h>

#include "ble_manager_central_private.h"

void blm_disc_clear(blm_disc_t *d)
{
    memset(d, 0, sizeof(*d));
}

bool blm_disc_add_svc(blm_disc_t *d, const uint8_t uuid[16], uint16_t start, uint16_t end)
{
    if (d->nsvc >= BLE_MANAGER_DISC_MAX_SVC)
    {
        d->more = true;
        return false;
    }

    memcpy(d->svc[d->nsvc].uuid, uuid, 16);
    d->svc[d->nsvc].start = start;
    d->svc[d->nsvc].end = end;
    d->nsvc++;
    return true;
}

static bool add_entry(blm_disc_t *d, uint8_t kind, const uint8_t uuid[16], uint8_t props,
                      uint16_t handle)
{
    ble_manager_disc_entry_t *e;

    if (d->n >= BLE_MANAGER_DISC_MAX_ENTRIES)
    {
        d->more = true;
        return false;
    }

    e = &d->e[d->n++];
    e->kind = kind;
    e->props = props;
    memcpy(e->uuid, uuid, 16);
    e->handle = handle;
    return true;
}

bool blm_disc_open_svc(blm_disc_t *d, uint8_t i)
{
    if (i >= d->nsvc)
    {
        return false;
    }

    return add_entry(d, BLE_MANAGER_DISC_SVC, d->svc[i].uuid, 0, d->svc[i].start);
}

bool blm_disc_add_chr(blm_disc_t *d, const uint8_t uuid[16], uint8_t props, uint16_t val)
{
    return add_entry(d, BLE_MANAGER_DISC_CHR, uuid, props, val);
}
