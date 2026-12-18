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
 * @file addon_bind_wire.c
 * @brief The `wire` module: the protobuf wire format for add-ons, over
 *        the pure reader and writers of addon_wire.c.
 *
 *   wire.fields(b [, off, len]) -> [[field, wt, value], ...] | nil
 *       wt 0 (varint), 1 (fixed64), 5 (fixed32): value is an int;
 *       wt 2: value is [off, len] into b (nothing is copied; a nested
 *       message is read with wire.fields(b, off, len)). 64 fields a call
 *       at most. nil for a malformed message or a range outside b.
 *   wire.varint(b, off) -> [value, next_off] | nil
 *   wire.put_varint(b, v) -> b
 *   wire.put_tag(b, field, wt) -> b
 *   wire.put_fixed32(b, v) -> b
 *
 * The readers never raise on bad bytes (only on arguments of the wrong
 * kind): a frame from the radio is not trusted.
 */
#include "addon_manager_private.h"
#include "addon_lib.h"

#include "esp_attr.h"

#include "berry.h"

/* addon_run only: one call at a time */
static addon_wire_field_t s_fields[ADDON_WIRE_FIELDS_MAX] EXT_RAM_BSS_ATTR;
static uint32_t s_calls EXT_RAM_BSS_ATTR;   /* a call inside a call (a
                                               deinit run by the GC) */

static const uint8_t *bytes_arg(bvm *vm, int i, size_t *len, const char *fn)
{
    const uint8_t *p = (be_top(vm) >= i && be_isbytes(vm, i))
                       ? be_tobytes(vm, i, len) : NULL;

    if (p == NULL)
    {
        be_raise(vm, "type_error", fn);
    }

    return p;
}

/* an optional int argument; false when it is there and not an int >= 0 */
static bool size_arg(bvm *vm, int i, size_t def, size_t *out)
{
    if (be_top(vm) < i || be_isnil(vm, i))
    {
        *out = def;
        return true;
    }

    /* a bint is 64 bits, a size_t 32 on the device: no cast before the
       range is known */
    if (!be_isint(vm, i) || be_toint(vm, i) < 0 ||
        (uint64_t)be_toint(vm, i) > (uint64_t)SIZE_MAX)
    {
        return false;
    }

    *out = (size_t)be_toint(vm, i);
    return true;
}

static void list_push_int(bvm *vm, bint v)
{
    be_pushint(vm, v);
    be_data_push(vm, -2);
    be_pop(vm, 1);
}

static int w_fields(bvm *vm)
{
    size_t size = 0;
    const uint8_t *b = bytes_arg(vm, 1, &size, "wire.fields(bytes [, off, len])");
    size_t off;
    size_t len;
    size_t n = 0;

    if (!size_arg(vm, 2, 0, &off) || off > size ||
        !size_arg(vm, 3, size - off, &len) ||
        !addon_wire_fields(b, size, off, len, s_fields, ADDON_WIRE_FIELDS_MAX, &n))
    {
        be_return_nil(vm);
    }

    uint32_t mine = ++s_calls;

    be_newobject(vm, "list");

    for (size_t i = 0; i < n; i++)
    {
        const addon_wire_field_t *f = &s_fields[i];

        if (s_calls != mine)
        {
            /* s_fields was written again by an inner call */
            be_raise(vm, "internal_error", "wire.fields ran inside itself");
        }

        be_newobject(vm, "list");
        list_push_int(vm, (bint)f->field);
        list_push_int(vm, (bint)f->wt);

        if (f->wt == ADDON_WT_LEN)
        {
            be_newobject(vm, "list");
            list_push_int(vm, (bint)f->off);
            list_push_int(vm, (bint)f->len);
            be_pop(vm, 1);              /* [off, len] left */
        }
        else
        {
            be_pushint(vm, (bint)f->value);
        }

        be_data_push(vm, -2);
        be_pop(vm, 2);                  /* the field's list left */
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    be_return(vm);
}

static int w_varint(bvm *vm)
{
    size_t size = 0;
    const uint8_t *b = bytes_arg(vm, 1, &size, "wire.varint(bytes, off)");
    size_t off;
    uint64_t v;

    if (!size_arg(vm, 2, 0, &off) || off > size ||
        !addon_wire_varint(b, size, &off, &v))
    {
        be_return_nil(vm);
    }

    be_newobject(vm, "list");
    list_push_int(vm, (bint)v);
    list_push_int(vm, (bint)off);
    be_pop(vm, 1);
    be_return(vm);
}

/* @p len bytes appended to the bytes object in argument 1, which is
   handed back */
static int append(bvm *vm, const uint8_t *data, size_t len)
{
    be_getmember(vm, 1, "append");
    be_pushvalue(vm, 1);
    be_pushbytes(vm, data, len);
    be_call(vm, 2);
    be_pop(vm, 3);
    be_pushvalue(vm, 1);
    be_return(vm);
}

static int w_put_varint(bvm *vm)
{
    size_t size;
    uint8_t out[ADDON_WIRE_VARINT_MAX];

    (void)bytes_arg(vm, 1, &size, "wire.put_varint(bytes, int)");

    if (be_top(vm) < 2 || !be_isint(vm, 2))
    {
        be_raise(vm, "type_error", "wire.put_varint(bytes, int)");
    }

    /* a negative int is written as protobuf writes an int64: 10 bytes */
    return append(vm, out, addon_wire_put_varint(out, (uint64_t)be_toint(vm, 2)));
}

static int w_put_tag(bvm *vm)
{
    size_t size;
    uint8_t out[ADDON_WIRE_VARINT_MAX];

    (void)bytes_arg(vm, 1, &size, "wire.put_tag(bytes, field, wt)");

    if (be_top(vm) < 3 || !be_isint(vm, 2) || !be_isint(vm, 3))
    {
        be_raise(vm, "type_error", "wire.put_tag(bytes, field, wt)");
    }

    bint field = be_toint(vm, 2);
    bint wt = be_toint(vm, 3);
    size_t n = (field > 0 && field <= (bint)UINT32_MAX && wt >= 0 && wt <= 7)
               ? addon_wire_put_tag(out, (uint32_t)field, (uint8_t)wt) : 0;

    if (n == 0)
    {
        be_raise(vm, "value_error", "wire.put_tag: field 1 to 536870911, wt 0, "
                 "1, 2 or 5");
    }

    return append(vm, out, n);
}

static int w_put_fixed32(bvm *vm)
{
    size_t size;
    uint8_t out[4];

    (void)bytes_arg(vm, 1, &size, "wire.put_fixed32(bytes, int)");

    if (be_top(vm) < 2 || !be_isint(vm, 2))
    {
        be_raise(vm, "type_error", "wire.put_fixed32(bytes, int)");
    }

    uint32_t v = (uint32_t)be_toint(vm, 2);

    for (int i = 0; i < 4; i++)
    {
        out[i] = (uint8_t)(v >> (8 * i));       /* little endian */
    }

    return append(vm, out, sizeof(out));
}

static void member(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setmember(vm, -2, name);
    be_pop(vm, 1);
}

void addon_bind_wire_register(bvm *vm)
{
    be_newmodule(vm);
    be_setname(vm, -1, "wire");
    member(vm, "fields", w_fields);
    member(vm, "varint", w_varint);
    member(vm, "put_varint", w_put_varint);
    member(vm, "put_tag", w_put_tag);
    member(vm, "put_fixed32", w_put_fixed32);
    be_setglobal(vm, "wire");
    be_pop(vm, 1);
}
