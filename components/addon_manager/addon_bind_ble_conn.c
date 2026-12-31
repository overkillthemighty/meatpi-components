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
 * @file addon_bind_ble_conn.c
 * @brief The Berry calls of `ble.connect` (2026-12-30, added to the `ble`
 *        module by addon_bind_ble.c; the link is addon_ble_conn.c, the pure
 *        rules addon_ble_conn_core.c):
 *
 *   ble.connect(addr, [opts,] fn) -> true | nil   addr "aa:bb:cc:dd:ee:ff"; opts
 *                       addr_type ("public" or "random"; the type of the last
 *                       scan report of that address, else public), timeout_ms
 *                       1000..10000 (5000). fn(ok, info): {mtu}, or {reason}.
 *                       nil when refused at once, with a W line
 *   ble.read(svc, chr, fn) -> true | nil          fn(data, nil) or fn(nil, err)
 *   ble.write(svc, chr, data, [opts,] [fn]) -> true | nil   opts {response:
 *                       true}; fn(ok, err)
 *   ble.subscribe(svc, chr, fn [, {stream}]) -> true | nil
 *                                                 fn(data, gap) per notification
 *   ble.unsubscribe(svc, chr) -> true | nil
 *   ble.services(fn) -> true | nil               2026-12-31: fn(list, nil, more) or
 *                       fn(nil, err); list: [{uuid, handle, chars: [{uuid, handle,
 *                       props: [words]}]}], more: the list was cut. One at a time
 *   ble.disconnect() -> bool                      true when a link was open
 *   ble.on_disconnect(fn)                         fn(reason)
 *   ble.connected() -> bool
 *
 * The callbacks live in two maps of the VM: ADDON_CONN_MAP ("disc") for as long
 * as the add-on runs and ADDON_CONN_FNS ("connect", "op:<n>", "sub:<uuids>") for
 * one link, a new map at its end. A call without the permission, or without a
 * link, answers nil with a W line (one in 10 s of each kind); a UUID that is no
 * UUID, an address that is no address and a wrong kind of argument raise.
 */
#include "addon_ble_conn.h"
#include "addon_ble_private.h"

#include <stdio.h>
#include <string.h>

#include "berry.h"

/* not identifiers: no add-on can name them */
const char ADDON_CONN_MAP[] = ".addon bleconn";
const char ADDON_CONN_FNS[] = ".addon bleconn fns";

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/* ---- the callbacks' maps ------------------------------------------------------------------ */

static void map_remove(bvm *vm, const char *map, const char *key)
{
    be_getglobal(vm, map);
    be_pushstring(vm, key);
    (void)be_data_remove(vm, -2);
    be_pop(vm, 2);
}

/* the function at @p arg (0: nil) under @p key, replacing one there */
static void map_set(bvm *vm, const char *map, const char *key, int arg)
{
    be_getglobal(vm, map);
    be_pushstring(vm, key);

    if (arg != 0)
    {
        be_pushvalue(vm, arg);
    }
    else
    {
        be_pushnil(vm);
    }

    (void)be_setindex(vm, -3);
    be_pop(vm, 3);
}

static void fns_new(bvm *vm)
{
    be_newmap(vm);
    be_setglobal(vm, ADDON_CONN_FNS);
    be_pop(vm, 1);
}

/* ---- the deliveries (addon_vm_call's body) ------------------------------------------------- */

static void kv_done(bvm *vm)
{
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

/* the map's own function at @p key left on the stack top, or false (the stack is
   as it was) */
static bool fetch(bvm *vm, const char *map, const char *key)
{
    be_getglobal(vm, map);
    be_pushstring(vm, key);
    (void)be_getindex(vm, -2);

    if (!be_isfunction(vm, -1))
    {
        be_pop(vm, 3);
        return false;
    }

    return true;
}

static void body(bvm *vm, void *arg)
{
    const addon_conn_call_t *c = arg;
    const char *map = (c->kind == ADDON_CC_DISC) ? ADDON_CONN_MAP : ADDON_CONN_FNS;
    const char *key = (c->kind == ADDON_CC_DISC) ? "disc" : c->key;
    int argc = 1;

    if (c->kind == ADDON_CC_FORGET)
    {
        map_remove(vm, ADDON_CONN_FNS, c->key);
        return;
    }

    bool have = fetch(vm, map, key);

    /* the link is over: its callbacks (the subscriptions' closures, a connect's)
       go whether or not there is an on_disconnect to call, and before it runs, so
       what it asks for (a new connect) is not lost with them (2026-12-30) */
    if (c->kind == ADDON_CC_CONNECT_FAIL || c->kind == ADDON_CC_DISC)
    {
        fns_new(vm);
    }

    if (!have)
    {
        return;
    }

    /* single use */
    if (c->kind == ADDON_CC_READ || c->kind == ADDON_CC_WRITE ||
        c->kind == ADDON_CC_CONNECT_OK || c->kind == ADDON_CC_DISCOVERED)
    {
        map_remove(vm, ADDON_CONN_FNS, key);
    }

    switch (c->kind)
    {
        case ADDON_CC_CONNECT_OK:
            be_pushbool(vm, true);
            be_newobject(vm, "map");
            be_pushstring(vm, "mtu");
            be_pushint(vm, (bint)c->mtu);
            kv_done(vm);
            be_pop(vm, 1);              /* the map instance is left */
            argc = 2;
            break;

        case ADDON_CC_CONNECT_FAIL:
            be_pushbool(vm, false);
            be_newobject(vm, "map");
            be_pushstring(vm, "reason");
            be_pushstring(vm, c->text);
            kv_done(vm);
            be_pop(vm, 1);
            argc = 2;
            break;

        case ADDON_CC_DISC:
            be_pushstring(vm, c->text);
            break;

        case ADDON_CC_READ:
            if (c->ok)
            {
                be_pushbytes(vm, c->data, c->len);
                be_pushnil(vm);
            }
            else
            {
                be_pushnil(vm);
                be_pushstring(vm, c->text);
            }

            argc = 2;
            break;

        case ADDON_CC_WRITE:
            be_pushbool(vm, c->ok);

            if (c->ok)
            {
                be_pushnil(vm);
            }
            else
            {
                be_pushstring(vm, c->text);
            }

            argc = 2;
            break;

        case ADDON_CC_DISCOVERED:       /* 2026-12-31 */
            if (c->ok)
            {
                addon_bind_ble_disc_push(vm, c->disc, c->len);
                be_pushnil(vm);
                be_pushbool(vm, c->more);
                argc = 3;
            }
            else
            {
                be_pushnil(vm);
                be_pushstring(vm, c->text);
                argc = 2;
            }

            break;

        default:                        /* NOTIFY: fn(data, gap) (2026-12-31) */
            be_pushbytes(vm, c->data, c->len);
            be_pushbool(vm, c->gap);
            argc = 2;
            break;
    }

    addon_ble_soft(vm, addon_vm_current(), be_pcall(vm, argc), "connect");
    be_pop(vm, be_top(vm));
}

addon_reason_t addon_ble_conn_deliver(addon_slot_t *s, const addon_conn_call_t *c)
{
    return addon_vm_call(s, body, (void *)c);
}

/* ---- arguments ------------------------------------------------------------------------------- */

/* a refusal or a missing link: nil and a W line */
static int refuse_call(bvm *vm, addon_slot_t *s, const char *call, const char *why)
{
    char line[ADDON_WARN_LINE];

    if (strcmp(why, ADDON_CONN_NOT_CONNECTED) == 0)
    {
        (void)addon_conn_notconn_text(line, sizeof(line), call);
        addon_ble_note(s, ADDON_NOTE_NOTCONN, "%s", line);
    }
    else
    {
        (void)addon_conn_call_refused_text(line, sizeof(line), call, why);
        addon_ble_note(s, ADDON_NOTE_CONN, "%s", line);
    }

    be_return_nil(vm);
}

static void raise_value(bvm *vm, const char *msg)
{
    be_raise(vm, "value_error", msg);
}

static void parse_uuids(bvm *vm, const char *call, addon_uuid_t *svc, addon_uuid_t *chr)
{
    char msg[ADDON_BO_MSG];

    if (!be_isstring(vm, 1) || !be_isstring(vm, 2) ||
        !addon_uuid_parse(be_tostring(vm, 1), svc) || !addon_uuid_parse(be_tostring(vm, 2), chr))
    {
        addon_conn_msg_uuid(msg, sizeof(msg), call);
        raise_value(vm, msg);
    }
}

/* opts[key] pushed (nil when absent): 3 values for the caller to pop */
static bool opt_get(bvm *vm, int map, const char *key)
{
    be_getmember(vm, map, ".p");
    be_pushstring(vm, key);
    (void)be_getindex(vm, -2);
    return !be_isnil(vm, -1);
}

/* ---- the calls ----------------------------------------------------------------------- */

static int m_connect(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    int top = be_top(vm);
    int fn = (top >= 3) ? 3 : 2;
    bool has = top >= 3 && be_ismapinstance(vm, 2);
    char msg[ADDON_BO_MSG];
    addon_conn_req_t r;
    bool have_type = false;

    if (top < 2 || !be_isstring(vm, 1) || !be_isfunction(vm, fn) ||
        (top >= 3 && !has && !be_isnil(vm, 2)))
    {
        be_raise(vm, "type_error", "ble.connect(address, [map,] function)");
    }

    memset(&r, 0, sizeof(r));
    r.timeout_ms = ADDON_CONN_TIMEOUT_DEF_MS;

    int said = -1;                      /* the address's own suffix (2026-12-31) */

    if (!addon_conn_addr_parse(be_tostring(vm, 1), r.addr, &said))
    {
        addon_conn_msg_addr(msg, sizeof(msg));
        raise_value(vm, msg);
    }

    if (has && opt_get(vm, 2, "addr_type"))
    {
        if (!be_isstring(vm, -1))
        {
            addon_conn_msg_opt_type(msg, sizeof(msg), "connect", "addr_type", ADDON_BO_TEXT);
            be_raise(vm, "type_error", msg);
        }

        if (!addon_conn_atype_parse(be_tostring(vm, -1), &r.addr_type))
        {
            addon_conn_msg_atype(msg, sizeof(msg));
            raise_value(vm, msg);
        }

        if (said >= 0 && said != r.addr_type)
        {
            addon_conn_msg_atype_conflict(msg, sizeof(msg), (uint8_t)said);
            raise_value(vm, msg);
        }

        have_type = true;
    }

    if (has)
    {
        be_pop(vm, 3);
    }

    if (said >= 0)
    {
        r.addr_type = (uint8_t)said;    /* the suffix is the address type */
        have_type = true;
    }

    if (has && opt_get(vm, 2, "timeout_ms"))
    {
        if (!be_isint(vm, -1))
        {
            addon_conn_msg_opt_type(msg, sizeof(msg), "connect", "timeout_ms", ADDON_BO_INT);
            be_raise(vm, "type_error", msg);
        }

        int64_t v = be_toint(vm, -1);

        if (!addon_conn_timeout_ok(v, msg, sizeof(msg)))
        {
            raise_value(vm, msg);
        }

        r.timeout_ms = (uint16_t)v;
    }

    if (has)
    {
        be_pop(vm, 3);
    }

    if (!have_type)
    {
        r.addr_type = addon_ble_conn_type_hint(addon_slot_index(s), r.addr);
    }

    const char *why = addon_ble_conn_start(s, &r);

    if (why != NULL)
    {
        char line[ADDON_WARN_LINE];

        (void)addon_conn_refused_text(line, sizeof(line), why);
        addon_ble_note(s, ADDON_NOTE_CONN, "%s", line);
        be_return_nil(vm);
    }

    map_set(vm, ADDON_CONN_FNS, "connect", fn);
    be_pushbool(vm, true);
    be_return(vm);
}

static int m_read(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    addon_uuid_t svc, chr;
    uint32_t op = 0;

    if (be_top(vm) < 3 || !be_isfunction(vm, 3))
    {
        be_raise(vm, "type_error", "ble.read(service, characteristic, function)");
    }

    parse_uuids(vm, "read", &svc, &chr);

    const char *why = addon_ble_conn_read(s, &svc, &chr, true, &op);

    if (why != NULL)
    {
        return refuse_call(vm, s, "read", why);
    }

    char key[ADDON_CONN_KEY_MAX];

    addon_conn_op_key(key, sizeof(key), op);
    map_set(vm, ADDON_CONN_FNS, key, 3);
    be_pushbool(vm, true);
    be_return(vm);
}

static int m_write(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    addon_uuid_t svc, chr;
    int top = be_top(vm);
    int next = 4;
    int fn = 0;
    bool has = false;
    bool response = true;
    const uint8_t *d = NULL;
    size_t n = 0;
    uint32_t op = 0;
    char msg[ADDON_BO_MSG];

    if (top >= next && be_ismapinstance(vm, next))
    {
        has = true;
        next++;
    }

    if (top >= next && be_isfunction(vm, next))
    {
        fn = next++;
    }

    if (top < 3 || top >= next)
    {
        be_raise(vm, "type_error",
                 "ble.write(service, characteristic, data, [map,] [function])");
    }

    if (be_isbytes(vm, 3))
    {
        d = be_tobytes(vm, 3, &n);
    }
    else if (be_isstring(vm, 3))
    {
        d = (const uint8_t *)be_tostring(vm, 3);
        n = (size_t)be_strlen(vm, 3);
    }
    else
    {
        be_raise(vm, "type_error",
                 "ble.write(service, characteristic, data, [map,] [function])");
    }

    parse_uuids(vm, "write", &svc, &chr);

    if (has && opt_get(vm, 4, "response"))
    {
        if (!be_isbool(vm, -1))
        {
            addon_conn_msg_opt_type(msg, sizeof(msg), "write", "response", ADDON_BO_BOOL);
            be_raise(vm, "type_error", msg);
        }

        response = be_tobool(vm, -1);
    }

    if (has)
    {
        be_pop(vm, 3);
    }

    const char *why = addon_ble_conn_write(s, &svc, &chr, d, n, response, fn != 0, &op);

    if (why != NULL)
    {
        return refuse_call(vm, s, "write", why);
    }

    if (fn != 0)
    {
        char key[ADDON_CONN_KEY_MAX];

        addon_conn_op_key(key, sizeof(key), op);
        map_set(vm, ADDON_CONN_FNS, key, fn);
    }

    be_pushbool(vm, true);
    be_return(vm);
}

/* 2026-12-31: opts of ble.subscribe at 4, a map: only "stream" (true or false) */
static bool sub_opts(bvm *vm, int map)
{
    char msg[ADDON_BO_MSG];
    bool stream = false;

    be_getmember(vm, map, ".p");
    be_pushiter(vm, -1);

    while (be_iter_hasnext(vm, -2))
    {
        be_iter_next(vm, -2);           /* the key, then the value */

        const char *key = be_isstring(vm, -2) ? be_tostring(vm, -2) : "?";

        if (!addon_conn_sub_opt_key_ok(key, msg, sizeof(msg)))
        {
            raise_value(vm, msg);
        }

        if (!be_isbool(vm, -1))
        {
            addon_conn_msg_opt_type(msg, sizeof(msg), "subscribe", "stream", ADDON_BO_BOOL);
            be_raise(vm, "type_error", msg);
        }

        stream = be_tobool(vm, -1);
        be_pop(vm, 2);
    }

    be_pop(vm, 2);
    return stream;
}

static int m_subscribe(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    addon_uuid_t svc, chr;
    uint32_t op = 0;
    int top = be_top(vm);

    bool has = top == 4 && !be_isnil(vm, 4);        /* nil: no options (2026-12-31) */

    if (top < 3 || top > 4 || !be_isfunction(vm, 3) || (has && !be_ismapinstance(vm, 4)))
    {
        be_raise(vm, "type_error", "ble.subscribe(service, characteristic, function, [map])");
    }

    parse_uuids(vm, "subscribe", &svc, &chr);

    bool stream = has && sub_opts(vm, 4);
    const char *why = addon_ble_conn_subscribe(s, &svc, &chr, true, stream, &op);

    if (why != NULL)
    {
        return refuse_call(vm, s, "subscribe", why);
    }

    char key[ADDON_CONN_KEY_MAX];

    addon_conn_sub_key(key, sizeof(key), svc.b, chr.b);
    map_set(vm, ADDON_CONN_FNS, key, 3);
    be_pushbool(vm, true);
    be_return(vm);
}

static int m_unsubscribe(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    addon_uuid_t svc, chr;
    uint32_t op = 0;

    if (be_top(vm) < 2)
    {
        be_raise(vm, "type_error", "ble.unsubscribe(service, characteristic)");
    }

    parse_uuids(vm, "unsubscribe", &svc, &chr);

    const char *why = addon_ble_conn_subscribe(s, &svc, &chr, false, false, &op);

    if (why != NULL)
    {
        return refuse_call(vm, s, "unsubscribe", why);
    }

    char key[ADDON_CONN_KEY_MAX];

    addon_conn_sub_key(key, sizeof(key), svc.b, chr.b);
    map_remove(vm, ADDON_CONN_FNS, key);
    be_pushbool(vm, true);
    be_return(vm);
}

/* 2026-12-31: ble.services(fn): what the device offers, without a UUID to ask for */
static int m_services(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    uint32_t op = 0;

    if (be_top(vm) < 1 || !be_isfunction(vm, 1))
    {
        be_raise(vm, "type_error", "ble.services(function)");
    }

    const char *why = addon_ble_conn_discover(s, &op);

    if (why != NULL)
    {
        return refuse_call(vm, s, "services", why);
    }

    char key[ADDON_CONN_KEY_MAX];

    addon_conn_op_key(key, sizeof(key), op);
    map_set(vm, ADDON_CONN_FNS, key, 1);
    be_pushbool(vm, true);
    be_return(vm);
}

static int m_disconnect(bvm *vm)
{
    be_pushbool(vm, addon_ble_conn_disconnect(cur(vm)));
    be_return(vm);
}

static int m_connected(bvm *vm)
{
    be_pushbool(vm, addon_ble_conn_up(addon_slot_index(cur(vm))));
    be_return(vm);
}

static int m_on_disconnect(bvm *vm)
{
    (void)cur(vm);

    if (be_top(vm) < 1 || !(be_isfunction(vm, 1) || be_isnil(vm, 1)))
    {
        be_raise(vm, "type_error", "ble.on_disconnect(function)");
    }

    map_set(vm, ADDON_CONN_MAP, "disc", be_isnil(vm, 1) ? 0 : 1);
    be_return_nil(vm);
}

/* the module is on the stack top (addon_bind_ble_register) */
void addon_bind_ble_conn_add(bvm *vm)
{
    static const bnfuncinfo FUNCS[] =
    {
        { "connect", m_connect },
        { "read", m_read },
        { "write", m_write },
        { "subscribe", m_subscribe },
        { "unsubscribe", m_unsubscribe },
        { "services", m_services },
        { "disconnect", m_disconnect },
        { "connected", m_connected },
        { "on_disconnect", m_on_disconnect },
    };

    be_newmap(vm);
    be_setglobal(vm, ADDON_CONN_MAP);
    be_pop(vm, 1);
    fns_new(vm);

    for (size_t i = 0; i < sizeof(FUNCS) / sizeof(FUNCS[0]); i++)
    {
        be_pushntvfunction(vm, FUNCS[i].function);
        be_setmember(vm, -2, FUNCS[i].name);
        be_pop(vm, 1);
    }
}
