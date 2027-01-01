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
 *   ble.state() -> map                  enabled (Bluetooth is up and its host
 *                       in sync: a scan can start), connected,
 *                       secured, pairing (open), scanning (this add-on's scan runs), scanners
 *                       (add-ons sharing the scan), profile
 *                       ("lean", "full" or "custom")
 *   ble.on_state(fn)                    fn(state) when it changes; one call
 *                       in 100 ms at most, with the latest state; nil takes
 *                       it away
 *   ble.scan([opts,] fn) -> true | nil  `ble.scan` only. fn(adv) per report;
 *                       nil when refused, with a W line saying why. opts:
 *                       interval_ms 20..10240 (100), window_ms 3..interval
 *                       (30), dup_filter (false: the controller's
 *                       duplicate filter, on it reports each device once
 *                       per scan), uuids (up to 4 texts: "180F" or 128 bit), mfg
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
#include "addon_ble_conn.h"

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

static void bad(bvm *vm, const char *kind, const char *msg)
{
    be_raise(vm, kind, msg);
}

static void bad_type(bvm *vm, const char *key, addon_bo_kind_t k)
{
    char msg[ADDON_BO_MSG];

    addon_ble_opt_type_msg(msg, sizeof(msg), key, k);
    bad(vm, "type_error", msg);
}

/* an int option; true when given (a range is checked by the caller) */
static bool opt_int(bvm *vm, bool has, const char *key, int64_t *out)
{
    char msg[ADDON_BO_MSG];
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
        bad_type(vm, key, ADDON_BO_INT);     /* a fraction is no integer */
    }

    *out = be_toint(vm, -1);
    be_pop(vm, 3);

    if (!addon_ble_opt_int_ok(key, *out, msg, sizeof(msg)))
    {
        bad(vm, "value_error", msg);
    }

    return true;
}

static void opt_dup(bvm *vm, bool *out)
{
    if (!opt_push(vm, "dup_filter"))
    {
        be_pop(vm, 3);
        return;
    }

    if (!be_isbool(vm, -1))
    {
        bad_type(vm, "dup_filter", ADDON_BO_BOOL);
    }

    *out = be_tobool(vm, -1);
    be_pop(vm, 3);
}

static void opt_uuids(bvm *vm, addon_ble_filter_t *f)
{
    char msg[ADDON_BO_MSG];

    if (!opt_push(vm, "uuids"))
    {
        be_pop(vm, 3);
        return;
    }

    if (!be_islistinstance(vm, -1))
    {
        bad_type(vm, "uuids", ADDON_BO_LIST);
    }

    be_getmember(vm, -1, ".p");

    int n = be_data_size(vm, -1);

    if (!addon_ble_opt_count_ok("uuids", (size_t)n, msg, sizeof(msg)))
    {
        bad(vm, "value_error", msg);
    }

    for (int i = 0; i < n; i++)
    {
        be_pushint(vm, i);
        (void)be_getindex(vm, -2);

        if (!be_isstring(vm, -1) ||
            !addon_uuid_parse(be_tostring(vm, -1), &f->uuid[f->n_uuids]))
        {
            addon_ble_opt_uuid_msg(msg, sizeof(msg));
            bad(vm, "value_error", msg);
        }

        f->n_uuids++;
        be_pop(vm, 2);
    }

    be_pop(vm, 4);                      /* .p, the key, the list, its data */
}

static void opt_prefix(bvm *vm, addon_ble_filter_t *f)
{
    char msg[ADDON_BO_MSG];

    if (!opt_push(vm, "name_prefix"))
    {
        be_pop(vm, 3);
        return;
    }

    if (!be_isstring(vm, -1))
    {
        bad_type(vm, "name_prefix", ADDON_BO_TEXT);
    }

    size_t n = (size_t)be_strlen(vm, -1);

    if (!addon_ble_opt_count_ok("name_prefix", n, msg, sizeof(msg)))
    {
        bad(vm, "value_error", msg);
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

    char msg[ADDON_BO_MSG];

    if (opt_int(vm, has, "interval_ms", &v))
    {
        c.interval_ms = (uint16_t)v;
    }

    if (opt_int(vm, has, "window_ms", &v))
    {
        c.window_ms = (uint16_t)v;

        if (!addon_ble_opt_window_ok(c.interval_ms, c.window_ms, msg,
                                     sizeof(msg)))
        {
            bad(vm, "value_error", msg);
        }
    }

    if (opt_int(vm, has, "mfg", &v))
    {
        c.filter.mfg = (int32_t)v;
    }

    if (opt_int(vm, has, "rssi_min", &v))
    {
        c.filter.has_rssi = true;
        c.filter.rssi_min = (int8_t)v;
    }

    if (opt_int(vm, has, "max_rate", &v))
    {
        c.max_rate = (uint8_t)v;
    }

    if (has)
    {
        opt_dup(vm, &c.dup_filter);
        opt_uuids(vm, &c.filter);
        opt_prefix(vm, &c.filter);
    }

    const char *why = addon_ble_start(s, &c);

    if (why != NULL)
    {
        char line[ADDON_WARN_LINE];

        (void)addon_ble_refused_text(line, sizeof(line), why);
        addon_ble_note(s, ADDON_NOTE_REFUSED, "%s", line);
        be_return_nil(vm);
    }

    addon_ble_handler(vm, s, "adv", fn);
    addon_ble_note(s, ADDON_NOTE_RUN,
                   "ble scan started (%u %s a second at most)",
                   (unsigned)c.max_rate, c.max_rate == 1 ? "report" : "reports");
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
        addon_ble_note(s, ADDON_NOTE_RUN, "ble scan stopped");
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

    addon_bind_ble_conn_add(vm);        /* 2026-12-30: ble.connect, read, ... */
    be_setglobal(vm, "ble");
    be_pop(vm, 1);
}
