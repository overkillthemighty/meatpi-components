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
 * @file addon_bind_ble.c
 * @brief The `ble` binding (2026-12-28), registered only with the
 *        permission `ble.state` or `ble.scan` (addon_ble.c holds the scan):
 *
 *   ble.state() -> map                  enabled (Bluetooth runs), connected,
 *                       secured, pairing (open), scanning (anyone's), profile
 *                       ("lean", "full" or "custom")
 *   ble.on_state(fn)                    fn(state) when it changes; one call
 *                       in 100 ms at most, with the latest state; nil takes
 *                       it away
 *   ble.scan([opts,] fn) -> true | nil  `ble.scan` only. fn(adv) per report;
 *                       nil when refused, with a W line saying why. opts:
 *                       interval_ms 20..10240 (100), window_ms 3..interval
 *                       (30), uuids (up to 4 texts: "180F" or 128 bit), mfg
 *                       (a company id), name_prefix (15 characters),
 *                       rssi_min (dBm), max_rate (1..20 a second, 10). Every
 *                       filter set must match; none: every report. adv:
 *                       addr, addr_type, rssi, name (or nil), uuids, mfg
 *                       (bytes with the company id, or nil), svc ({uuid:
 *                       bytes}), data (the raw payload)
 *   ble.scan_stop() -> bool
 *
 * Without `ble.scan` the two scan calls raise permission_error. A bad kind
 * or range of an option raises (type_error, value_error), like serial.open.
 */
#include "addon_ble.h"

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

static addon_slot_t *cur_scan(bvm *vm, const char *what)
{
    addon_slot_t *s = cur(vm);

    if (!addon_perm_ble_scan_ok(&s->man.perms))
    {
        char msg[48];

        snprintf(msg, sizeof(msg), "%s needs the permission ble.scan", what);
        be_raise(vm, "permission_error", msg);
    }

    return s;
}

static int m_state(bvm *vm)
{
    (void)cur(vm);
    addon_ble_push_state(vm);
    be_return(vm);
}

static int m_on_state(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) < 1 || !(be_isfunction(vm, 1) || be_isnil(vm, 1)))
    {
        be_raise(vm, "type_error", "ble.on_state(function)");
    }

    addon_ble_handler(vm, s, "state", be_isnil(vm, 1) ? 0 : 1);
    be_return_nil(vm);
}

/* ---- the options ------------------------------------------------------------ */

/* opts[key] pushed (nil when absent); 3 values are left for the caller to pop */
static bool opt_push(bvm *vm, const char *key)
{
    be_getmember(vm, 1, ".p");
    be_pushstring(vm, key);
    (void)be_getindex(vm, -2);
    return !be_isnil(vm, -1);
}

static void bad(bvm *vm, const char *kind, const char *key, const char *what)
{
    char msg[64];

    snprintf(msg, sizeof(msg), "ble.scan: %s %s", key, what);
    be_raise(vm, kind, msg);
}

/* an int option within [lo, hi]; true when given */
static bool opt_int(bvm *vm, bool has, const char *key, int64_t lo, int64_t hi,
                    int64_t *out)
{
    bool given = has && opt_push(vm, key);

    if (!given)
    {
        if (has)
        {
            be_pop(vm, 3);
        }

        return false;
    }

    if (!be_isint(vm, -1))
    {
        bad(vm, "type_error", key, "must be an integer");
    }

    *out = be_toint(vm, -1);
    be_pop(vm, 3);

    if (*out < lo || *out > hi)
    {
        char what[40];

        snprintf(what, sizeof(what), "must be %d..%d", (int)lo, (int)hi);
        bad(vm, "value_error", key, what);
    }

    return true;
}

static void opt_uuids(bvm *vm, addon_ble_filter_t *f)
{
    if (!opt_push(vm, "uuids"))
    {
        be_pop(vm, 3);
        return;
    }

    if (!be_islistinstance(vm, -1))
    {
        bad(vm, "type_error", "uuids", "must be a list of texts");
    }

    be_getmember(vm, -1, ".p");

    int n = be_data_size(vm, -1);

    if (n > ADDON_BLE_F_UUIDS)
    {
        bad(vm, "value_error", "uuids", "holds 4 at most");
    }

    for (int i = 0; i < n; i++)
    {
        be_pushint(vm, i);
        (void)be_getindex(vm, -2);

        if (!be_isstring(vm, -1) ||
            !addon_uuid_parse(be_tostring(vm, -1), &f->uuid[f->n_uuids]))
        {
            bad(vm, "value_error", "uuids", "holds a text that is not a UUID");
        }

        f->n_uuids++;
        be_pop(vm, 2);
    }

    be_pop(vm, 4);                      /* .p, the key, the list, its data */
}

static void opt_prefix(bvm *vm, addon_ble_filter_t *f)
{
    if (!opt_push(vm, "name_prefix"))
    {
        be_pop(vm, 3);
        return;
    }

    if (!be_isstring(vm, -1))
    {
        bad(vm, "type_error", "name_prefix", "must be a text");
    }

    size_t n = (size_t)be_strlen(vm, -1);

    if (n > ADDON_BLE_PREFIX)
    {
        bad(vm, "value_error", "name_prefix", "holds 15 characters at most");
    }

    memcpy(f->prefix, be_tostring(vm, -1), n);
    f->prefix[n] = '\0';
    f->prefix_len = (uint8_t)n;
    be_pop(vm, 3);
}

static int m_scan(bvm *vm)
{
    addon_slot_t *s = cur_scan(vm, "ble.scan");
    int top = be_top(vm);
    int fn = (top >= 2) ? 2 : 1;
    bool has = top >= 2 && be_ismapinstance(vm, 1);

    if (top < 1 || !be_isfunction(vm, fn) ||
        (top >= 2 && !has && !be_isnil(vm, 1)))
    {
        be_raise(vm, "type_error", "ble.scan([map,] function)");
    }

    addon_ble_scan_cfg_t c;
    int64_t v = 0;

    memset(&c, 0, sizeof(c));
    addon_ble_filter_init(&c.filter);
    c.max_rate = ADDON_BLE_RATE_DEF;

    if (opt_int(vm, has, "interval_ms", 20, 10240, &v))
    {
        c.interval_ms = (uint16_t)v;
    }

    if (opt_int(vm, has, "window_ms", 3, 10240, &v))
    {
        c.window_ms = (uint16_t)v;

        if (c.window_ms > (c.interval_ms != 0 ? c.interval_ms : 100))
        {
            bad(vm, "value_error", "window_ms", "is longer than interval_ms");
        }
    }

    if (opt_int(vm, has, "mfg", 0, 0xFFFF, &v))
    {
        c.filter.mfg = (int32_t)v;
    }

    if (opt_int(vm, has, "rssi_min", -127, 20, &v))
    {
        c.filter.has_rssi = true;
        c.filter.rssi_min = (int8_t)v;
    }

    if (opt_int(vm, has, "max_rate", 1, ADDON_BLE_RATE_MAX, &v))
    {
        c.max_rate = (uint8_t)v;
    }

    if (has)
    {
        opt_uuids(vm, &c.filter);
        opt_prefix(vm, &c.filter);
    }

    const char *why = addon_ble_start(s, &c);

    if (why != NULL)
    {
        addon_ble_note(s, "ble.scan refused: %s", why);
        be_return_nil(vm);
    }

    addon_ble_handler(vm, s, "adv", fn);
    addon_ble_note(s, "ble scan started (%u reports a second at most)",
                   (unsigned)c.max_rate);
    be_pushbool(vm, true);
    be_return(vm);
}

static int m_scan_stop(bvm *vm)
{
    addon_slot_t *s = cur_scan(vm, "ble.scan_stop");
    bool was = addon_ble_stop(s);

    if (was)
    {
        addon_ble_handler(vm, s, "adv", 0);
        addon_ble_note(s, "ble scan stopped");
    }

    be_pushbool(vm, was);
    be_return(vm);
}

void addon_bind_ble_register(bvm *vm)
{
    static const bnfuncinfo MODULE[] =
    {
        { "state", m_state },
        { "on_state", m_on_state },
        { "scan", m_scan },
        { "scan_stop", m_scan_stop },
    };

    be_newmap(vm);
    be_setglobal(vm, ADDON_BLE_MAP);
    be_pop(vm, 1);

    be_newmodule(vm);
    be_setname(vm, -1, "ble");

    for (size_t i = 0; i < sizeof(MODULE) / sizeof(MODULE[0]); i++)
    {
        be_pushntvfunction(vm, MODULE[i].function);
        be_setmember(vm, -2, MODULE[i].name);
        be_pop(vm, 1);
    }

    be_setglobal(vm, "ble");
    be_pop(vm, 1);
}
