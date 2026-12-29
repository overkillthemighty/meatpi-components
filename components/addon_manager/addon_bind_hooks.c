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
 * @file addon_bind_hooks.c
 * @brief The bindings that drive what the manifest declared (Phase 3).
 *        They run on addon_run inside the VM's protected call; each
 *        writes a C cache under addon_lock() that the event_manager task
 *        reads, so no reader ever enters a VM.
 *
 *   set_status(id, on) -> bool      a declared status; false: not declared
 *   on_action(name, fn)             fn(args) runs when a rule runs
 *                                   <id>.<name>; a second call replaces it
 *   set_value(name, v) -> bool      a declared value: a finite number, a
 *                                   bool or a text of 47 characters at most
 *   clear_value(name) -> bool       the value goes missing
 *   settings() -> map               the saved settings, defaults filled in
 *
 * Not `status`, `set` and `clear`: a global an add-on assigns (`status =
 * 1` in its main file) replaces the binding of that name, and these three
 * are names an add-on uses for its own data; `set` and `clear` also say
 * nothing of what they set.
 */
#include "addon_manager_private.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "berry.h"
#include "event_manager.h"

static const char *TAG = "addon_manager";

/* not an identifier: no add-on can name it */
const char ADDON_ACT_MAP[] = ".addon actions";

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/** A W line, ADDON_WARN_MAX a run: an add-on in a loop does not fill the
 *  log. */
void addon_warn(addon_slot_t *s, const char *fmt, ...)
{
    char line[128];                     /* publish's sentences: 2026-12-29 */
    va_list ap;

    if (s->warnings >= ADDON_WARN_MAX)
    {
        return;
    }

    s->warnings++;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    ESP_LOGW(TAG, "%s: %s%s", s->man.id, line,
             (s->warnings == ADDON_WARN_MAX) ? " (no more of these this run)"
                                             : "");
}

static const char *arg_name(bvm *vm, const char *usage)
{
    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", usage);
    }

    return be_tostring(vm, 1);
}

static int find_status(const addon_hooks_t *h, const char *id)
{
    for (uint8_t i = 0; i < h->n_status; i++)
    {
        if (strcmp(h->status[i].id, id) == 0)
        {
            return i;
        }
    }

    return -1;
}

static int find_action(const addon_hooks_t *h, const char *name)
{
    for (uint8_t i = 0; i < h->n_actions; i++)
    {
        if (strcmp(h->action[i].name, name) == 0)
        {
            return i;
        }
    }

    return -1;
}

static int find_value(const addon_hooks_t *h, const char *name)
{
    for (uint8_t i = 0; i < h->n_values; i++)
    {
        if (strcmp(h->value[i].name, name) == 0)
        {
            return i;
        }
    }

    return -1;
}

/* ---- set_status ---------------------------------------------------------- */

static int b_set_status(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *id = arg_name(vm, "set_status(id, on)");
    int i = find_status(&s->man.hooks, id);

    if (i < 0)
    {
        addon_warn(s, "set_status: %s is not a status of its manifest", id);
        be_pushbool(vm, false);
        be_return(vm);
    }

    bool on = be_top(vm) >= 2 && be_tobool(vm, 2);

    addon_lock();

    bool changed = addon_hs_set_status(&s->hs, (uint8_t)i, on);

    addon_unlock();

    if (changed)
    {
        /* a hint: the event_manager task reads it and announces the edge */
        event_manager_status_changed(s->man.hooks.status[i].id);
    }

    be_pushbool(vm, true);
    be_return(vm);
}

/* ---- on_action ----------------------------------------------------------- */

static int b_on_action(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = arg_name(vm, "on_action(name, function)");
    char msg[80];

    if (be_top(vm) < 2 || !be_isfunction(vm, 2))
    {
        be_raise(vm, "type_error", "on_action(name, function)");
    }

    int i = find_action(&s->man.hooks, name);

    if (i < 0)
    {
        snprintf(msg, sizeof(msg), "on_action: %s is not an action of its "
                 "manifest", name);
        be_raise(vm, "value_error", msg);
    }

    be_getglobal(vm, ADDON_ACT_MAP);
    be_pushstring(vm, s->man.hooks.action[i].name);
    be_pushvalue(vm, 2);
    be_setindex(vm, -3);                /* a second call replaces the handler */
    be_pop(vm, 3);

    addon_lock();
    s->hs.handlers |= (uint8_t)(1u << i);
    addon_unlock();
    be_return_nil(vm);
}

/* ---- set_value / clear_value -------------------------------------------- */

static int b_set_value(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = arg_name(vm, "set_value(name, value)");
    int i = find_value(&s->man.hooks, name);
    addon_val_t v;

    memset(&v, 0, sizeof(v));

    if (i < 0)
    {
        addon_warn(s, "set_value: %s is not a value of its manifest", name);
        be_pushbool(vm, false);
        be_return(vm);
    }

    if (be_top(vm) < 2)
    {
        v.type = ADDON_VAL_NONE;
    }
    else if (be_isint(vm, 2))
    {
        v.type = ADDON_VAL_INT;
        v.v.i = (int64_t)be_toint(vm, 2);
    }
    else if (be_isreal(vm, 2) && isfinite((double)be_toreal(vm, 2)))
    {
        /* nan and inf are no number a template or `when` could use */
        v.type = ADDON_VAL_REAL;
        v.v.f = (double)be_toreal(vm, 2);
    }
    else if (be_isbool(vm, 2))
    {
        v.type = ADDON_VAL_BOOL;
        v.v.b = be_tobool(vm, 2);
    }
    else if (be_isstring(vm, 2) && be_strlen(vm, 2) < ADDON_VAL_STR_LEN)
    {
        v.type = ADDON_VAL_STR;
        snprintf(v.v.s, sizeof(v.v.s), "%s", be_tostring(vm, 2));
    }

    if (v.type == ADDON_VAL_NONE)
    {
        addon_warn(s, "set_value: %s takes a finite number, a bool or a text of "
             "47 characters at most", name);
        be_pushbool(vm, false);
        be_return(vm);
    }

    addon_lock();
    s->hs.val[i] = v;
    addon_unlock();
    be_pushbool(vm, true);
    be_return(vm);
}

static int b_clear_value(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *name = arg_name(vm, "clear_value(name)");
    int i = find_value(&s->man.hooks, name);

    if (i < 0)
    {
        addon_warn(s, "clear_value: %s is not a value of its manifest", name);
        be_pushbool(vm, false);
        be_return(vm);
    }

    addon_lock();
    s->hs.val[i].type = ADDON_VAL_NONE;  /* missing */
    addon_unlock();
    be_pushbool(vm, true);
    be_return(vm);
}

/* ---- settings() and the handler's argument --------------------------------- */

/* 2026-12-28: a text is in the message's pool, up to 255 bytes */
static void map_put_arg(bvm *vm, const addon_arg_t *a, const char *pool)
{
    be_pushstring(vm, a->key);

    switch (a->type)
    {
        case ADDON_VAL_INT: be_pushint(vm, (bint)a->v.i); break;
        case ADDON_VAL_REAL: be_pushreal(vm, (breal)a->v.f); break;
        case ADDON_VAL_BOOL: be_pushbool(vm, a->v.b); break;
        case ADDON_VAL_STR: be_pushstring(vm, addon_arg_text(a, pool)); break;
        default: be_pushnil(vm); break;
    }

    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

void addon_bind_push_args(bvm *vm, const addon_act_msg_t *m)
{
    be_newobject(vm, "map");            /* the instance, then its .p */

    for (uint8_t i = 0; i < m->n && i < ADDON_ARGS_MAX; i++)
    {
        map_put_arg(vm, &m->args[i], m->text);
    }

    be_pop(vm, 1);                      /* the instance is left */
}

static int b_settings(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const addon_hooks_t *h = &s->man.hooks;

    be_newobject(vm, "map");

    for (uint8_t i = 0; i < h->n_settings; i++)
    {
        addon_setval_t v;

        addon_lock();
        v = s->set[i];
        addon_unlock();
        be_pushstring(vm, h->setting[i].key);

        switch (h->setting[i].type)
        {
            case ADDON_SET_INT: be_pushint(vm, (bint)v.i); break;
            case ADDON_SET_BOOL: be_pushbool(vm, v.b); break;
            default: be_pushstring(vm, (v.s != NULL) ? v.s : ""); break;
        }

        be_data_insert(vm, -3);
        be_pop(vm, 2);
    }

    be_pop(vm, 1);
    be_return(vm);
}

void addon_bind_hooks_register(bvm *vm)
{
    be_newmap(vm);
    be_setglobal(vm, ADDON_ACT_MAP);
    be_pop(vm, 1);

    be_regfunc(vm, "set_status", b_set_status);
    be_regfunc(vm, "on_action", b_on_action);
    be_regfunc(vm, "set_value", b_set_value);
    be_regfunc(vm, "clear_value", b_clear_value);
    be_regfunc(vm, "settings", b_settings);
}
