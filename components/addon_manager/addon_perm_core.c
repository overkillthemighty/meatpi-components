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
 * @file addon_perm_core.c
 * @brief PURE (2026-12-30, add-on update checker, phase 0): the public
 *        permissions API. addon_manager_perms_parse() reads a list of
 *        permission names with the manifest's table and rules (it goes
 *        through addon_perm_add(), so there is one table, in addon_perm.c);
 *        addon_manager_perms_added() says what a new version asks for that
 *        the installed one does not grant. Host-tested.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

#define NAME_BUF   32           /* the manifest's name buffer: 31 + NUL    */
#define NAMES_MAX  UINT8_MAX    /* the manifest's count limit              */

static esp_err_t refuse(char *why, size_t cap, const char *sentence)
{
    if (why != NULL && cap > 0)
    {
        snprintf(why, cap, "%s", sentence);
    }

    return ESP_ERR_INVALID_ARG;
}

esp_err_t addon_manager_perms_parse(const char *const *names, size_t n,
                                    addon_perms_t *out, char *why, size_t cap)
{
    if (why != NULL && cap > 0)
    {
        why[0] = '\0';
    }

    if (out == NULL || (n > 0 && names == NULL))
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));

    for (size_t i = 0; i < n; i++)
    {
        const char *name = names[i];

        if (name == NULL || name[0] == '\0')
        {
            memset(out, 0, sizeof(*out));
            return refuse(why, cap, "permissions must be a list of names");
        }

        if (i >= NAMES_MAX)
        {
            memset(out, 0, sizeof(*out));
            return refuse(why, cap, "permissions has too many names");
        }

        bool fit = strlen(name) < NAME_BUF;
        addon_perm_result_t r = fit ? addon_perm_add(out, name)
                                    : ADDON_PERM_UNKNOWN;

        if (r == ADDON_PERM_OK)
        {
            continue;
        }

        memset(out, 0, sizeof(*out));

        if (r == ADDON_PERM_TOO_MANY)
        {
            return refuse(why, cap, "permissions: 4 serial:VID:PID names at most");
        }

        if (!fit)
        {
            return refuse(why, cap, "permissions: a name is not known");
        }

        if (why != NULL && cap > 0)
        {
            snprintf(why, cap, "permission \"%s\" is not known", name);
        }

        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

/* does @p old grant the manifest word @p bit (ble.scan and ble.connect
   include ble.state)? */
static bool covered(const addon_perms_t *old, uint16_t bit)
{
    if (bit == ADDON_PERM_BLE_STATE)
    {
        return (old->bits & (ADDON_PERM_BLE_STATE | ADDON_PERM_BLE_SCAN |
                             ADDON_PERM_BLE_CONNECT | ADDON_PERM_BLE_PICKED)) != 0;
    }

    /* 2026-12-31: a plain ble.connect covers ble.connect:picked, not the reverse */
    if (bit == ADDON_PERM_BLE_PICKED)
    {
        return (old->bits & (ADDON_PERM_BLE_PICKED | ADDON_PERM_BLE_CONNECT)) != 0;
    }

    return (old->bits & bit) != 0;
}

/* what @p neu asks for beyond @p old, as a permission set of its own */
static void diff(const addon_perms_t *old, const addon_perms_t *neu,
                 addon_perms_t *d)
{
    memset(d, 0, sizeof(*d));
    d->serial_any = neu->serial_any && !old->serial_any;

    /* a plain `serial` of the new version covers its own ids */
    for (uint8_t i = 0; i < neu->n_serial && !neu->serial_any; i++)
    {
        if (!addon_perm_serial_ok(old, neu->vid[i], neu->pid[i]))
        {
            d->vid[d->n_serial] = neu->vid[i];
            d->pid[d->n_serial] = neu->pid[i];
            d->n_serial++;
        }
    }

    for (unsigned b = 0; b < 16; b++)
    {
        uint16_t bit = (uint16_t)(1u << b);

        if ((neu->bits & bit) == 0 || bit == ADDON_PERM_SERIAL ||
            covered(old, bit))
        {
            continue;
        }

        /* ble.state is part of the new ble.scan / ble.connect: not named */
        if (bit == ADDON_PERM_BLE_STATE &&
            (neu->bits & (ADDON_PERM_BLE_SCAN | ADDON_PERM_BLE_CONNECT |
                          ADDON_PERM_BLE_PICKED)) != 0)
        {
            continue;
        }

        d->bits |= bit;
    }
}

size_t addon_manager_perms_added(const addon_perms_t *old,
                                 const addon_perms_t *neu, char *names_out,
                                 size_t cap)
{
    addon_perms_t none;
    addon_perms_t d;
    char name[NAME_BUF];
    size_t count = 0;
    size_t at = 0;
    bool full = false;

    if (names_out != NULL && cap > 0)
    {
        names_out[0] = '\0';
    }

    if (neu == NULL)
    {
        return 0;
    }

    memset(&none, 0, sizeof(none));
    diff((old != NULL) ? old : &none, neu, &d);

    for (unsigned i = 0; addon_perm_name(&d, i, name, sizeof(name)); i++)
    {
        size_t need = strlen(name) + ((count > 0) ? 1 : 0);

        count++;

        if (names_out == NULL || cap == 0 || full || at + need + 1 > cap)
        {
            full = true;
            continue;
        }

        at += (size_t)snprintf(names_out + at, cap - at, "%s%s",
                               (count > 1) ? "," : "", name);
    }

    return count;
}

bool addon_perms_same(const addon_perms_t *a, const addon_perms_t *b)
{
    return addon_manager_perms_added(a, b, NULL, 0) == 0 &&
           addon_manager_perms_added(b, a, NULL, 0) == 0;
}
