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
 * @file addon_manifest_ble.c
 * @brief The `ble` block of manifest.json (2026-12-28): what the add-on
 *        says it needs from Bluetooth, for the combination check
 *        (addon_ble_check.c). Pure. No block: an add-on counts as `scan:
 *        true` when it asks for ble.scan (ble.state alone
 *        listens to the link and does not scan); the block and the
 *        permission must agree.
 *
 *   "ble": { "scan": true, "connect": "none", "lease_s": 20, "every_s": 60 }
 *
 * `connect` is "none", "lease" or "long" (2026-12-30; before that only "none"
 * was accepted). With a mode other than "none" the permission ble.connect is
 * required, and the permission needs a block that says so. Without a block,
 * the permission means "lease" with lease_s 20 and every_s 60. `lease_s` and
 * `every_s` are checked together.
 */
#include "addon_manager_private.h"
#include "addon_ble.h"

#include <string.h>

static esp_err_t whole(addon_js_t *j, uint32_t lo, uint32_t hi, uint32_t *out,
                       const char *sentence)
{
    double d;

    if (!addon_js_number(j, &d) || d < lo || d > hi || d != (double)(uint32_t)d)
    {
        return addon_js_refuse(j, sentence);
    }

    *out = (uint32_t)d;
    return ESP_OK;
}

static esp_err_t connect_value(addon_js_t *j, addon_ble_decl_t *b)
{
    char v[8];
    bool fit;

    if (!addon_js_string(j, v, sizeof(v), &fit) || !fit ||
        (strcmp(v, "none") != 0 && strcmp(v, "lease") != 0 &&
         strcmp(v, "long") != 0))
    {
        return addon_js_refuse(j, "ble.connect must be \"none\", \"lease\" or "
                               "\"long\"");
    }

    b->connect = (strcmp(v, "lease") == 0) ? ADDON_BLE_CONN_LEASE
               : (strcmp(v, "long") == 0)  ? ADDON_BLE_CONN_LONG
                                           : ADDON_BLE_CONN_NONE;
    return ESP_OK;
}

esp_err_t addon_manifest_ble_parse(addon_js_t *j, addon_manifest_t *m)
{
    addon_ble_decl_t *b = &m->ble;

    if (!addon_js_eat(j, '{'))
    {
        return addon_js_refuse(j, "ble must be an object");
    }

    b->declared = true;
    b->scan = false;

    if (addon_js_eat(j, '}'))
    {
        return ESP_OK;
    }

    do
    {
        char key[16];
        bool fit;
        esp_err_t e = ESP_OK;

        if (!addon_js_string(j, key, sizeof(key), &fit) || !addon_js_eat(j, ':'))
        {
            return addon_js_malformed(j);
        }

        if (fit && strcmp(key, "scan") == 0)
        {
            if (addon_js_literal(j, "true"))
            {
                b->scan = true;
            }
            else if (!addon_js_literal(j, "false"))
            {
                return addon_js_refuse(j, "ble.scan must be true or false");
            }
        }
        else if (fit && strcmp(key, "connect") == 0)
        {
            e = connect_value(j, b);
        }
        else if (fit && strcmp(key, "lease_s") == 0)
        {
            uint32_t lease = 0;

            e = whole(j, 1, ADDON_BLE_LEASE_MAX_S, &lease,
                      "ble.lease_s must be a whole number from 1 to 60");
            b->lease_s = (uint16_t)lease;
        }
        else if (fit && strcmp(key, "every_s") == 0)
        {
            e = whole(j, 1, ADDON_BLE_EVERY_MAX_S, &b->every_s,
                      "ble.every_s must be a whole number from 1 to 86400");
        }
        else if (!addon_js_skip(j, 2))
        {
            return addon_js_malformed(j);
        }

        if (e != ESP_OK)
        {
            return e;
        }
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, '}') ? ESP_OK : addon_js_malformed(j);
}

esp_err_t addon_manifest_ble_check(addon_js_t *j, const addon_manifest_t *m)
{
    const addon_ble_decl_t *b = &m->ble;

    if (b->lease_s != 0 && b->every_s != 0 && b->every_s < b->lease_s)
    {
        return addon_js_refuse(j, "ble.every_s must not be less than "
                               "ble.lease_s");
    }

    /* the block and the permission say the same (2026-12-28): a block that
       says scan false while ble.scan is asked for would scan unseen by the
       check, and one that says true without it never scans */
    bool perm = addon_perm_ble_scan_ok(&m->perms);

    if (b->declared && !b->scan && perm)
    {
        return addon_js_refuse(j, "ble.scan is false but the permission "
                               "ble.scan is asked for");
    }

    if (b->declared && b->scan && !perm)
    {
        return addon_js_refuse(j, "ble.scan is true but the permission "
                               "ble.scan is not asked for");
    }

    /* the same for connecting (2026-12-30) */
    bool cperm = addon_perm_ble_connect_ok(&m->perms);

    if (b->declared && b->connect == ADDON_BLE_CONN_NONE && cperm)
    {
        return addon_js_refuse(j, "ble.connect is \"none\" but the permission "
                               "ble.connect is asked for");
    }

    if (b->declared && b->connect != ADDON_BLE_CONN_NONE && !cperm)
    {
        return addon_js_refusef(j, "ble.connect is \"%s\" but the permission "
                                "ble.connect is not asked for",
                                b->connect == ADDON_BLE_CONN_LONG ? "long" : "lease");
    }

    return ESP_OK;
}

addon_ble_conn_t addon_manifest_ble_conn(const addon_manifest_t *m)
{
    if (m->ble.declared)
    {
        return (addon_ble_conn_t)m->ble.connect;
    }

    /* no block: the permission means the v1 defaults of a lease */
    return addon_perm_ble_connect_ok(&m->perms) ? ADDON_BLE_CONN_LEASE
                                                : ADDON_BLE_CONN_NONE;
}

uint16_t addon_manifest_ble_lease_s(const addon_manifest_t *m)
{
    return m->ble.lease_s != 0 ? m->ble.lease_s : ADDON_BLE_LEASE_DEF_S;
}

uint32_t addon_manifest_ble_every_s(const addon_manifest_t *m)
{
    return m->ble.every_s != 0 ? m->ble.every_s : ADDON_BLE_EVERY_DEF_S;
}

bool addon_manifest_ble_scans(const addon_manifest_t *m)
{
    if (m->ble.declared)
    {
        return m->ble.scan;
    }

    return addon_perm_ble_scan_ok(&m->perms);   /* ble.state alone does not scan */
}
