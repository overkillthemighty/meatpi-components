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
 * @file addon_bind_serial.c
 * @brief The `serial` binding, registered only with the permission
 *        `serial` or `serial:VID:PID` (addon_serial.c holds the port):
 *
 *   serial.open([opts]) -> port | nil   opts: vid and pid (a filter,
 *                       within the permission), baud 115200, bits 8,
 *                       parity "n" (n o e m s), stop 1 (1, 2, 15 for
 *                       1.5), dtr true, rts true (set in one request),
 *                       idle_ms 0 (no gap marking; 60000 at most)
 *   serial.error() -> text | nil        why this add-on's last open() or
 *                       write() failed: no_device, owned:<owner>,
 *                       console_on, not_permitted, filter, no_memory,
 *                       line, timeout, rate, closed
 *   serial.info() -> map                present, vid, pid, kind ("cdc" or "cp210x"),
 *                       owner (nil when free), attaches
 *   serial.on_attach(fn)                fn(info) when a device it may
 *                       open is bound (reopen here)
 *   port.on_data(fn) -> bool            fn(data, info): data bytes, 1 KB
 *                       at most, empty for a quiet line (once per quiet
 *                       period); info {gap, dropped, t_ms}: idle_ms of
 *                       quiet before these bytes (measured as they
 *                       arrived), bytes lost since the last call, the
 *                       first byte's arrival (ms since boot)
 *   port.on_close(fn) -> bool           fn(reason): detached, released
 *   port.write(b) -> n | nil            512 bytes at most, 100 ms, 4 KB/s
 *   port.line(baud [, dtr, rts]) -> bool
 *   port.close()                        on_close("released"), at once
 *
 * A port is an instance of a class no global names; its number (.g)
 * is checked on every call, so an old port does nothing.
 */
#include "addon_manager_private.h"
#include "addon_sbuf.h"

#include <stdio.h>
#include <string.h>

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

static int nil_because(bvm *vm, addon_slot_t *s, const char *reason)
{
    if (reason != s->serial_why)
    {
        snprintf(s->serial_why, sizeof(s->serial_why), "%s", reason);
    }

    be_return_nil(vm);
}

enum { OPT_INT, OPT_BOOL, OPT_LETTER };

/* opts[key], of @p kind (an int, a bool, a one-letter text: its letter);
   @p def when absent. Raises for another kind or outside [lo, hi] */
static int64_t opt(bvm *vm, const char *key, int kind, int64_t def,
                   int64_t lo, int64_t hi)
{
    int64_t v = def;
    bool given = false;
    bool ok = true;

    if (be_top(vm) >= 1 && be_ismapinstance(vm, 1))
    {
        be_getmember(vm, 1, ".p");
        be_pushstring(vm, key);

        if (be_getindex(vm, -2) && !be_isnil(vm, -1))
        {
            given = true;

            if (kind == OPT_BOOL && be_isbool(vm, -1))
            {
                v = be_tobool(vm, -1) ? 1 : 0;
            }
            else if (kind == OPT_INT && be_isint(vm, -1))
            {
                v = be_toint(vm, -1);
            }
            else if (kind == OPT_LETTER && be_isstring(vm, -1) &&
                     be_strlen(vm, -1) == 1)
            {
                v = (unsigned char)be_tostring(vm, -1)[0];
            }
            else
            {
                ok = false;
            }
        }

        be_pop(vm, 3);
    }

    if (!ok || (given && (v < lo || v > hi)))
    {
        char msg[48];

        snprintf(msg, sizeof(msg), "serial.open: %s is not allowed", key);
        be_raise(vm, ok ? "value_error" : "type_error", msg);
    }

    return v;
}

/* ---- the module ---------------------------------------------------------- */

static int m_error(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (s->serial_why[0] == '\0')
    {
        be_return_nil(vm);
    }

    be_pushstring(vm, s->serial_why);
    be_return(vm);
}

static int m_info(bvm *vm)
{
    (void)cur(vm);
    addon_serial_push_info(vm);
    be_return(vm);
}

static int m_on_attach(bvm *vm)
{
    (void)cur(vm);

    if (be_top(vm) < 1 || !(be_isfunction(vm, 1) || be_isnil(vm, 1)))
    {
        be_raise(vm, "type_error", "serial.on_attach(function)");
    }

    addon_serial_handler(vm, "attach", be_isnil(vm, 1) ? 0 : 1);
    be_return_nil(vm);
}

/* ---- the port's methods (self is argument 1) ------------------------------ */

/* this port's number; 0 (never a port's) when self is not a port */
static uint32_t gen_of(bvm *vm)
{
    uint32_t g = 0;

    if (be_top(vm) >= 1 && be_isinstance(vm, 1))
    {
        be_getmember(vm, 1, ".g");
        g = be_isint(vm, -1) ? (uint32_t)be_toint(vm, -1) : 0;
        be_pop(vm, 1);
    }

    return g;
}

static int p_on(bvm *vm, const char *key, const char *usage)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) < 2 || !(be_isfunction(vm, 2) || be_isnil(vm, 2)))
    {
        be_raise(vm, "type_error", usage);
    }

    bool ok = addon_serial_ok(s, gen_of(vm));

    if (ok)
    {
        addon_serial_handler(vm, key, be_isnil(vm, 2) ? 0 : 2);
    }

    be_pushbool(vm, ok);
    be_return(vm);
}

static int p_on_data(bvm *vm)
{
    return p_on(vm, "data", "port.on_data(function)");
}

static int p_on_close(bvm *vm)
{
    return p_on(vm, "close", "port.on_close(function)");
}

static int p_write(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    size_t len = 0;
    size_t written = 0;

    if (be_top(vm) < 2 || !be_isbytes(vm, 2))
    {
        be_raise(vm, "type_error", "port.write(bytes)");
    }

    const uint8_t *data = be_tobytes(vm, 2, &len);

    if (len > ADDON_TX_MAX)
    {
        be_raise(vm, "value_error", "port.write: 512 bytes at most");
    }

    const char *reason = addon_serial_write(s, gen_of(vm), data, len,
                                            &written);

    if (reason != NULL)
    {
        return nil_because(vm, s, reason);
    }

    be_pushint(vm, (bint)written);
    be_return(vm);
}

static int p_line(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    int top = be_top(vm);

    if (top < 2 || !be_isint(vm, 2) ||
        (top >= 3 && !be_isbool(vm, 3)) || (top >= 4 && !be_isbool(vm, 4)))
    {
        be_raise(vm, "type_error", "port.line(baud [, dtr, rts])");
    }

    bint baud = be_toint(vm, 2);
    bool dtr = (top >= 3) ? be_tobool(vm, 3) : true;
    bool rts = (top >= 4) ? be_tobool(vm, 4) : true;

    be_pushbool(vm, baud >= 300 && baud <= 4000000 &&
                    addon_serial_line(s, gen_of(vm), (uint32_t)baud, dtr,
                                      rts));
    be_return(vm);
}

static int p_close(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (!addon_serial_close(s, gen_of(vm)))
    {
        be_return_nil(vm);
    }

    /* its on_close at once, within this call's time; the handlers go
       first, so a new open() in it keeps its own */
    be_getglobal(vm, ADDON_SERIAL_MAP);
    be_pushstring(vm, "close");
    be_getindex(vm, -2);
    addon_serial_handler(vm, "data", 0);
    addon_serial_handler(vm, "close", 0);

    if (be_isfunction(vm, -1))
    {
        be_pushstring(vm, "released");
        addon_serial_soft(vm, s, be_pcall(vm, 1), "close");
    }

    be_return_nil(vm);
}

/* the port's class: made once a VM (Berry keeps it by this table), no
   global names it */
static const bnfuncinfo PORT[] =
{
    { ".g", NULL },
    { "on_data", p_on_data },
    { "on_close", p_on_close },
    { "write", p_write },
    { "line", p_line },
    { "close", p_close },
    { NULL, NULL },
};

static int m_open(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) >= 1 && !be_isnil(vm, 1) && !be_ismapinstance(vm, 1))
    {
        be_raise(vm, "type_error", "serial.open([map])");
    }

    int32_t vid = (int32_t)opt(vm, "vid", OPT_INT, -1, 0, 0xFFFF);
    int32_t pid = (int32_t)opt(vm, "pid", OPT_INT, -1, 0, 0xFFFF);
    addon_line_t ln =
    {
        .baud = (uint32_t)opt(vm, "baud", OPT_INT, 115200, 300, 4000000),
        .bits = (uint8_t)opt(vm, "bits", OPT_INT, 8, 5, 8),
        .parity = (char)opt(vm, "parity", OPT_LETTER, 'n', 'a', 'z'),
        .stop = (uint8_t)opt(vm, "stop", OPT_INT, 1, 1, 15),
        .dtr = opt(vm, "dtr", OPT_BOOL, 1, 0, 1) != 0,
        .rts = opt(vm, "rts", OPT_BOOL, 1, 0, 1) != 0,
        .idle_ms = (uint32_t)opt(vm, "idle_ms", OPT_INT, 0, 0, 60000),
    };
    uint32_t gen = 0;

    if ((vid < 0) != (pid < 0))
    {
        be_raise(vm, "value_error", "serial.open: vid and pid go together");
    }

    const char *reason = addon_serial_open(s, vid, pid, &ln, &gen);

    if (reason != NULL)
    {
        return nil_because(vm, s, reason);
    }

    s->serial_why[0] = '\0';
    addon_serial_handler(vm, "data", 0);
    addon_serial_handler(vm, "close", 0);
    be_pushclass(vm, "serial_port", PORT);
    be_call(vm, 0);                     /* the class becomes its instance */
    be_pushint(vm, (bint)gen);
    be_setmember(vm, -2, ".g");
    be_pop(vm, 1);
    be_return(vm);
}

void addon_bind_serial_register(bvm *vm)
{
    static const bnfuncinfo MODULE[] =
    {
        { "open", m_open },
        { "error", m_error },
        { "info", m_info },
        { "on_attach", m_on_attach },
    };

    be_newmap(vm);
    be_setglobal(vm, ADDON_SERIAL_MAP);
    be_pop(vm, 1);

    be_newmodule(vm);
    be_setname(vm, -1, "serial");

    for (size_t i = 0; i < sizeof(MODULE) / sizeof(MODULE[0]); i++)
    {
        be_pushntvfunction(vm, MODULE[i].function);
        be_setmember(vm, -2, MODULE[i].name);
        be_pop(vm, 1);
    }

    be_setglobal(vm, "serial");
    be_pop(vm, 1);
}
