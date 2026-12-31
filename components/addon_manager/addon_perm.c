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
 * @file addon_perm.c
 * @brief PURE: the manifest's `permissions`, read into what they grant.
 *        Default deny: an unknown name refuses the manifest (a typo fails
 *        closed), and a binding whose permission is not granted is never
 *        registered in the add-on's VM. Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_ble.h"

#include <stdio.h>
#include <string.h>

typedef struct
{
    const char *name;
    uint16_t    bit;
} perm_word_t;

/* every name but `serial`, in the order GET /api/addons lists them (the
   ble names last, 2026-12-28; usb.info after them, 2026-12-31) */
static const perm_word_t WORDS[] =
{
    { "values.read", ADDON_PERM_VALUES_READ },
    { "events.read", ADDON_PERM_EVENTS_READ },
    { "store",       ADDON_PERM_STORE },
    { "secrets",     ADDON_PERM_SECRETS },
    { "logger",      ADDON_PERM_LOGGER },
    { "sd",          ADDON_PERM_SD },
    { "ble.state",   ADDON_PERM_BLE_STATE },
    { "ble.scan",    ADDON_PERM_BLE_SCAN },
    { "ble.connect", ADDON_PERM_BLE_CONNECT },
    { "ble.connect:picked", ADDON_PERM_BLE_PICKED },
    { "publish",     ADDON_PERM_PUBLISH },
    { "usb.info",    ADDON_PERM_USB_INFO },
};

#define N_WORDS (sizeof(WORDS) / sizeof(WORDS[0]))

/* 1 to 4 hex digits from *p up to @p stop; *p moves past them */
static bool hex16(const char **p, char stop, uint16_t *out)
{
    unsigned v = 0;
    int n = 0;

    for (; **p != stop; (*p)++, n++)
    {
        char c = **p;
        int d = (c >= '0' && c <= '9') ? c - '0'
              : (c >= 'a' && c <= 'f') ? c - 'a' + 10
              : (c >= 'A' && c <= 'F') ? c - 'A' + 10 : -1;

        if (d < 0 || n >= 4)
        {
            return false;
        }

        v = v * 16u + (unsigned)d;
    }

    *out = (uint16_t)v;
    return n >= 1;
}

static addon_perm_result_t add_serial_id(addon_perms_t *p, const char *ids)
{
    uint16_t vid;
    uint16_t pid;

    if (!hex16(&ids, ':', &vid) || *ids++ != ':' || !hex16(&ids, '\0', &pid))
    {
        return ADDON_PERM_UNKNOWN;
    }

    for (uint8_t i = 0; i < p->n_serial; i++)
    {
        if (p->vid[i] == vid && p->pid[i] == pid)
        {
            return ADDON_PERM_OK;
        }
    }

    if (p->n_serial >= ADDON_SERIAL_IDS_MAX)
    {
        return ADDON_PERM_TOO_MANY;
    }

    p->vid[p->n_serial] = vid;
    p->pid[p->n_serial] = pid;
    p->n_serial++;
    p->bits |= ADDON_PERM_SERIAL;
    return ADDON_PERM_OK;
}

addon_perm_result_t addon_perm_add(addon_perms_t *p, const char *name)
{
    if (p == NULL || name == NULL)
    {
        return ADDON_PERM_UNKNOWN;
    }

    if (strcmp(name, "serial") == 0)
    {
        p->serial_any = true;
        p->bits |= ADDON_PERM_SERIAL;
        return ADDON_PERM_OK;
    }

    if (strncmp(name, "serial:", 7) == 0)
    {
        return add_serial_id(p, name + 7);
    }

    for (size_t i = 0; i < N_WORDS; i++)
    {
        if (strcmp(name, WORDS[i].name) == 0)
        {
            p->bits |= WORDS[i].bit;
            return ADDON_PERM_OK;
        }
    }

    return ADDON_PERM_UNKNOWN;
}

bool addon_perm_serial_ok(const addon_perms_t *p, uint16_t vid, uint16_t pid)
{
    if (p == NULL || (p->bits & ADDON_PERM_SERIAL) == 0)
    {
        return false;
    }

    if (p->serial_any)
    {
        return true;
    }

    for (uint8_t i = 0; i < p->n_serial; i++)
    {
        if (p->vid[i] == vid && p->pid[i] == pid)
        {
            return true;
        }
    }

    return false;
}

bool addon_perm_ble_state_ok(const addon_perms_t *p)
{
    return p != NULL &&
           (p->bits & (ADDON_PERM_BLE_STATE | ADDON_PERM_BLE_SCAN |
                       ADDON_PERM_BLE_CONNECT | ADDON_PERM_BLE_PICKED)) != 0;
}

bool addon_perm_ble_scan_ok(const addon_perms_t *p)
{
    return p != NULL && (p->bits & ADDON_PERM_BLE_SCAN) != 0;
}

bool addon_perm_ble_connect_ok(const addon_perms_t *p)
{
    return p != NULL &&
           (p->bits & (ADDON_PERM_BLE_CONNECT | ADDON_PERM_BLE_PICKED)) != 0;
}

bool addon_perm_ble_picked_only(const addon_perms_t *p)
{
    return p != NULL && (p->bits & ADDON_PERM_BLE_PICKED) != 0 &&
           (p->bits & ADDON_PERM_BLE_CONNECT) == 0;
}

bool addon_perm_name(const addon_perms_t *p, unsigned i, char *out,
                     size_t len)
{
    if (p == NULL || out == NULL || len == 0)
    {
        return false;
    }

    if (p->serial_any)
    {
        if (i == 0)
        {
            return snprintf(out, len, "serial") < (int)len;
        }

        i--;
    }

    if (i < p->n_serial)
    {
        return snprintf(out, len, "serial:%04x:%04x", (unsigned)p->vid[i],
                        (unsigned)p->pid[i]) < (int)len;
    }

    i -= p->n_serial;

    for (size_t w = 0; w < N_WORDS; w++)
    {
        if ((p->bits & WORDS[w].bit) != 0 && i-- == 0)
        {
            return snprintf(out, len, "%s", WORDS[w].name) < (int)len;
        }
    }

    return false;
}
