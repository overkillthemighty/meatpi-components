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
 * @file addon_bind_ble_disc.c
 * @brief The Berry list `ble.services` gives its callback (2026-12-31):
 *        [{uuid, handle, chars: [{uuid, handle, props: [words]}]}]. Built on
 *        addon_run under the add-on's memory accounting, from the entries the
 *        host task copied (addon_ble_disc.h). The UUID text is addon_uuid_format's,
 *        the one ble.read, ble.write and ble.subscribe accept.
 */
#include "addon_ble_disc.h"

#include <string.h>

#include "berry.h"

/* the key and value are on the stack top, the map's data at -3 */
static void kv_done(bvm *vm)
{
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

static void put_uuid_handle(bvm *vm, const addon_disc_entry_t *e)
{
    char text[ADDON_UUID_TEXT_MAX];
    addon_uuid_t u;

    memcpy(u.b, e->uuid, 16);
    addon_uuid_format(&u, text, sizeof(text));
    be_pushstring(vm, "uuid");
    be_pushstring(vm, text);
    kv_done(vm);
    be_pushstring(vm, "handle");
    be_pushint(vm, (bint)e->handle);
    kv_done(vm);
}

/* a list of the words of @p props, pushed as the value of the key "props"
   (the map's data at -2 below the key) */
static void put_props(bvm *vm, uint8_t props)
{
    const char *w[8];
    size_t n = addon_disc_props_words(props, w);

    be_pushstring(vm, "props");
    be_newobject(vm, "list");

    for (size_t i = 0; i < n; i++)
    {
        be_pushstring(vm, w[i]);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);                      /* the list's data: the instance is the value */
    kv_done(vm);
}

static void push_chr(bvm *vm, const addon_disc_entry_t *e)
{
    be_newobject(vm, "map");
    put_uuid_handle(vm, e);
    put_props(vm, e->props);
    be_pop(vm, 1);                      /* the map instance is left */
}

static void put_chars(bvm *vm, const addon_disc_group_t *g)
{
    be_pushstring(vm, "chars");
    be_newobject(vm, "list");

    for (size_t i = 0; i < g->nchr; i++)
    {
        push_chr(vm, &g->chr[i]);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    kv_done(vm);
}

void addon_bind_ble_disc_push(bvm *vm, const addon_disc_entry_t *e, size_t n)
{
    addon_disc_group_t g;
    size_t pos = 0;

    be_newobject(vm, "list");

    while (addon_disc_next(e, n, &pos, &g))
    {
        be_newobject(vm, "map");
        put_uuid_handle(vm, g.svc);
        put_chars(vm, &g);
        be_pop(vm, 1);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);                      /* the list's data: the list is left */
}
