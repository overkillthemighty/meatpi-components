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
 * @file addon_ble_push.c
 * @brief What an add-on is shown of Bluetooth (2026-12-28): the link state
 *        map and the advertisement map (split from addon_ble.c).
 */
#include <stdio.h>
#include <string.h>

#include "berry.h"

#include "addon_ble.h"
#include "ble_manager.h"

/* the key and its value at the top of the map instance's data */
static void kv_done(bvm *vm)
{
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

static void kv_int(bvm *vm, const char *key, int64_t v)
{
    be_pushstring(vm, key);
    be_pushint(vm, (bint)v);
    kv_done(vm);
}

static void kv_bool(bvm *vm, const char *key, bool v)
{
    be_pushstring(vm, key);
    be_pushbool(vm, v);
    kv_done(vm);
}

static void kv_text(bvm *vm, const char *key, const char *t, size_t n)
{
    be_pushstring(vm, key);

    if (t != NULL)
    {
        be_pushnstring(vm, t, n);
    }
    else
    {
        be_pushnil(vm);
    }

    kv_done(vm);
}

static void kv_bytes(bvm *vm, const char *key, const uint8_t *b, size_t n)
{
    be_pushstring(vm, key);

    if (b != NULL)
    {
        be_pushbytes(vm, b, n);
    }
    else
    {
        be_pushnil(vm);
    }

    kv_done(vm);
}

void addon_ble_push_state(bvm *vm)
{
    const char *profile = ble_manager_ram_profile();

    be_newobject(vm, "map");            /* the instance, then its .p */
    kv_bool(vm, "enabled", ble_manager_is_ready());   /* up and in sync */
    kv_bool(vm, "connected", ble_manager_is_connected());
    kv_bool(vm, "secured", ble_manager_is_secured());
    kv_bool(vm, "pairing", ble_manager_pairing_is_enabled());
    kv_bool(vm, "scanning", ble_manager_scanning(NULL, 0));
    kv_text(vm, "profile", profile, strlen(profile));
    be_pop(vm, 1);                      /* the instance is left */
}

void addon_ble_push_state(bvm *vm)
{
    const char *profile = ble_manager_ram_profile();
    addon_slot_t *cs = addon_vm_current();

    be_newobject(vm, "map");            /* the instance, then its .p */
    kv_bool(vm, "enabled", ble_manager_is_ready());   /* up and in sync */
    kv_bool(vm, "connected", ble_manager_is_connected());
    kv_bool(vm, "secured", ble_manager_is_secured());
    kv_bool(vm, "pairing", ble_manager_pairing_is_enabled());
    /* this add-on's scan runs (2026-12-28; it said anyone's before), and
       how many add-ons share the scan */
    kv_bool(vm, "scanning", cs != NULL && addon_ble_scanning(addon_slot_index(cs)));
    kv_int(vm, "scanners", addon_ble_scanners());
    kv_text(vm, "profile", profile, strlen(profile));
    be_pop(vm, 1);                      /* the instance is left */
}

void addon_ble_push_adv(bvm *vm, const addon_ble_rep_t *r)
{
    addon_ad_t ad;
    char text[ADDON_UUID_TEXT_MAX];

    addon_ad_parse(r->data, r->len, &ad);
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", r->addr[0],
             r->addr[1], r->addr[2], r->addr[3], r->addr[4], r->addr[5]);
    be_newobject(vm, "map");
    kv_text(vm, "addr", text, strlen(text));
    kv_int(vm, "addr_type", r->addr_type);
    kv_int(vm, "rssi", r->rssi);
    kv_text(vm, "name", ad.has_name ? (const char *)r->data + ad.name_off : NULL,
            ad.name_len);
    kv_bytes(vm, "mfg", ad.has_mfg ? r->data + ad.mfg_off : NULL, ad.mfg_len);
    kv_bytes(vm, "data", r->data, r->len);

    be_pushstring(vm, "uuids");
    be_newobject(vm, "list");

    for (uint8_t i = 0; i < ad.n_uuids; i++)
    {
        addon_uuid_format(&ad.uuid[i], text, sizeof(text));
        be_pushstring(vm, text);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    kv_done(vm);

    be_pushstring(vm, "svc");
    be_newobject(vm, "map");

    for (uint8_t i = 0; i < ad.n_svc; i++)
    {
        addon_uuid_format(&ad.svc[i].uuid, text, sizeof(text));
        kv_bytes(vm, text, r->data + ad.svc[i].off, ad.svc[i].len);
    }

    be_pop(vm, 1);
    kv_done(vm);
    be_pop(vm, 1);                      /* the adv map is left */
}

