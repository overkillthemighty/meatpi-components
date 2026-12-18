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
 * @file addon_bind_sd.c
 * @brief The `sd` permission's module (2026-12-18): an add-on's own folder
 *        /sd/addons/<id>/ on the card, registered in a VM only when the
 *        manifest grants it. The operations are addon_sd.c; the rules
 *        addon_sd_core.c. A call that cannot be done answers false / nil
 *        and sd.error() says why (a wrong kind of argument raises).
 *
 *   sd.append(name, data) -> bool       data: a text or bytes, 16384 at most
 *   sd.write(name, data) -> bool        replaces the whole file atomically
 *   sd.read(name [, offset [, len]]) -> bytes | nil   len 16384 at most
 *   sd.size(name) -> int | nil
 *   sd.list() -> [{name, size}] | nil   at most 32 files
 *   sd.remove(name) -> bool
 *   sd.free() -> int | nil              bytes left of its quota
 *   sd.error() -> text | nil            why the last call failed: no_card,
 *                 name, quota, too_big, files, card_full, not_found, io
 */
#include "addon_manager_private.h"

#include "berry.h"

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

static const char *name_arg(bvm *vm, const char *usage)
{
    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", usage);
    }

    return be_tostring(vm, 1);
}

/* argument 2 as bytes: a bytes object or a text */
static const uint8_t *data_arg(bvm *vm, size_t *len, const char *usage)
{
    if (be_top(vm) >= 2 && be_isbytes(vm, 2))
    {
        return be_tobytes(vm, 2, len);
    }

    if (be_top(vm) >= 2 && be_isstring(vm, 2))
    {
        *len = (size_t)be_strlen(vm, 2);
        return (const uint8_t *)be_tostring(vm, 2);
    }

    be_raise(vm, "type_error", usage);
    return NULL;
}

/* argument @p i as a whole number of 0 or more; @p def when absent */
static uint32_t count_arg(bvm *vm, int i, uint32_t def, const char *usage)
{
    if (be_top(vm) < i || be_isnil(vm, i))
    {
        return def;
    }

    if (!be_isint(vm, i))
    {
        be_raise(vm, "type_error", usage);
    }

    int64_t v = (int64_t)be_toint(vm, i);

    if (v < 0 || v > (int64_t)UINT32_MAX)
    {
        be_raise(vm, "value_error", usage);
    }

    return (uint32_t)v;
}

static int answer_bool(bvm *vm, const char *why)
{
    be_pushbool(vm, why == NULL);
    be_return(vm);
}

static int m_append(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = name_arg(vm, "sd.append(name, data)");
    size_t len = 0;
    const uint8_t *data = data_arg(vm, &len, "sd.append(name, data)");

    return answer_bool(vm, addon_sd_append(s, name, data, len));
}

static int m_write(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = name_arg(vm, "sd.write(name, data)");
    size_t len = 0;
    const uint8_t *data = data_arg(vm, &len, "sd.write(name, data)");

    return answer_bool(vm, addon_sd_write(s, name, data, len));
}

static int m_read(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = name_arg(vm, "sd.read(name [, offset [, len]])");
    uint32_t off = count_arg(vm, 2, 0, "sd.read: offset is 0 or more");
    uint32_t len = count_arg(vm, 3, ADDON_SD_CALL_MAX, "sd.read: len is 0 or more");
    const uint8_t *data = NULL;
    size_t n = 0;

    if (addon_sd_read(s, name, off, len, &data, &n) != NULL)
    {
        be_return_nil(vm);
    }

    be_pushbytes(vm, data, n);
    be_return(vm);
}

static int m_size(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = name_arg(vm, "sd.size(name)");
    uint32_t size = 0;

    if (addon_sd_size(s, name, &size) != NULL)
    {
        be_return_nil(vm);
    }

    be_pushint(vm, (bint)size);
    be_return(vm);
}

static int m_remove(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    return answer_bool(vm, addon_sd_remove(s, name_arg(vm, "sd.remove(name)")));
}

static int m_free(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    uint32_t left = 0;

    if (addon_sd_free_bytes(s, &left) != NULL)
    {
        be_return_nil(vm);
    }

    be_pushint(vm, (bint)left);
    be_return(vm);
}

/* one {name, size} map, left on the stack above its list */
static void push_entry(bvm *vm, const addon_sd_entry_t *e)
{
    be_newobject(vm, "map");            /* the instance, then its .p */
    be_pushstring(vm, "name");
    be_pushstring(vm, e->name);
    be_data_insert(vm, -3);
    be_pop(vm, 2);
    be_pushstring(vm, "size");
    be_pushint(vm, (bint)e->size);
    be_data_insert(vm, -3);
    be_pop(vm, 2);
    be_pop(vm, 1);                      /* the instance is left */
}

static int m_list(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const addon_sd_entry_t *e = NULL;
    size_t n = 0;

    if (addon_sd_list(s, &e, &n) != NULL)
    {
        be_return_nil(vm);
    }

    be_newobject(vm, "list");

    for (size_t i = 0; i < n; i++)
    {
        push_entry(vm, &e[i]);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    be_return(vm);
}

static int m_error(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (s->sd_why[0] == '\0')
    {
        be_return_nil(vm);
    }

    be_pushstring(vm, s->sd_why);
    be_return(vm);
}

static void member(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setmember(vm, -2, name);
    be_pop(vm, 1);
}

void addon_bind_sd_register(bvm *vm)
{
    be_newmodule(vm);
    be_setname(vm, -1, "sd");
    member(vm, "append", m_append);
    member(vm, "write", m_write);
    member(vm, "read", m_read);
    member(vm, "size", m_size);
    member(vm, "list", m_list);
    member(vm, "remove", m_remove);
    member(vm, "free", m_free);
    member(vm, "error", m_error);
    be_setglobal(vm, "sd");
    be_pop(vm, 1);
}
