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
 * @file addon_bind.c
 * @brief The add-on's own bindings (not script_engine's: those assume the
 *        one-shot runner). Registered inside the VM's first protected
 *        call. None blocks, none allocates C memory a raise could skip.
 *
 *   log(...) / print(...)   one I line, "<id>: <the values>"
 *   millis()                ms since boot
 *   every(ms, fn) -> id     fn every ms (100 ms or more)
 *   after(ms, fn) -> id     fn once, ms from now
 *   cancel(id) -> bool      the add-on's own timer
 *   emit(name [, map]) -> bool   an event with the add-on's id as source
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "berry.h"
#include "be_vector.h"
#include "be_vm.h"                      /* the call depth: log() nesting */
#include "event_manager.h"

#define ADDON_DELAY_MAX_MS  (24 * 3600 * 1000) /* a day */
#define ADDON_LOG_LINE      200

static const char *TAG = "addon_manager";

/* not an identifier: no add-on can name it */
const char ADDON_CB_MAP[] = ".addon timers";

static char s_line[ADDON_LOG_LINE] EXT_RAM_BSS_ATTR;
static em_event_t s_ev EXT_RAM_BSS_ATTR;

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/* 2026-12-30: be_tostring() on an argument may run the add-on's own
   tostring(), which may call log() again. The outer line keeps s_line; a
   call nested once writes its line through a small local buffer (cut at
   NESTED_LINE); one nested deeper is dropped and counted, said on the next
   outer line. Bounded: one static line and one small local buffer. The depth
   is set back at the start of every VM call (addon_bind_log_reset). Within
   a call, an error thrown out of a tostring() and caught by the add-on skips
   the decrement: a log() no deeper in the Berry call stack than the outer
   one cannot be nested in it, so it sets the depth back too (2026-12-31). */
#define ADDON_LOG_NESTED_LINE   80
static uint8_t s_log_depth EXT_RAM_BSS_ATTR;
static uint16_t s_log_dropped EXT_RAM_BSS_ATTR;
static size_t s_log_outer EXT_RAM_BSS_ATTR;    /* the outer log()'s call depth */

void addon_bind_log_reset(void)
{
    s_log_depth = 0;
    s_log_dropped = 0;
}

static size_t log_fill(bvm *vm, char *buf, size_t cap)
{
    int top = be_top(vm);
    size_t n = 0;

    buf[0] = '\0';

    for (int i = 1; i <= top && n + 1 < cap; i++)
    {
        const char *t = be_tostring(vm, i);
        int w = snprintf(buf + n, cap - n, "%s%s",
                         (i > 1) ? " " : "", t ? t : "");

        /* snprintf says what it wanted: past the end it is cut */
        n = (w < 0) ? n : (n + (size_t)w < cap) ? n + (size_t)w : cap - 1;
    }

    return n;
}

static int b_log(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    size_t calls = (size_t)be_stack_count(&vm->callstack);

    if (s_log_depth > 0 && calls <= s_log_outer)
    {
        s_log_depth = 0;                /* the outer one was thrown out of */
        s_log_dropped = 0;
    }

    if (s_log_depth >= 2)
    {
        s_log_dropped++;
        be_return_nil(vm);
    }

    char small[ADDON_LOG_NESTED_LINE];
    bool nested = s_log_depth > 0;
    char *line = nested ? small : s_line;
    size_t cap = nested ? sizeof(small) : sizeof(s_line);

    if (!nested)
    {
        s_log_outer = calls;
    }

    s_log_depth++;
    size_t n = log_fill(vm, line, cap);
    s_log_depth--;

    if (!nested && s_log_dropped > 0)
    {
        snprintf(line + n, cap - n, " (%u nested log calls dropped)",
                 (unsigned)s_log_dropped);
        s_log_dropped = 0;
    }

    ESP_LOGI(TAG, "%s: %s%s", s->man.id, nested ? "(nested) " : "", line);
    be_return_nil(vm);
}

static int b_millis(bvm *vm)
{
    be_pushint(vm, (bint)(esp_timer_get_time() / 1000));
    be_return(vm);
}

static void remember(bvm *vm, uint32_t id, int fn_index)
{
    be_getglobal(vm, ADDON_CB_MAP);
    be_pushint(vm, (bint)id);
    be_pushvalue(vm, fn_index);
    be_data_insert(vm, -3);
    be_pop(vm, 3);
}

void addon_bind_forget_timer(bvm *vm, uint32_t id)
{
    be_getglobal(vm, ADDON_CB_MAP);
    be_pushint(vm, (bint)id);
    be_data_remove(vm, -2);
    be_pop(vm, 2);
}

static int add_timer(bvm *vm, bool periodic)
{
    addon_slot_t *s = cur(vm);
    const char *fn = periodic ? "every" : "after";
    char msg[80];

    if (be_top(vm) < 2 || !be_isint(vm, 1) || !be_isfunction(vm, 2))
    {
        snprintf(msg, sizeof(msg), "%s(ms, function)", fn);
        be_raise(vm, "type_error", msg);
    }

    bint ms = be_toint(vm, 1);

    if (ms < (periodic ? ADDON_EVERY_MIN_MS : 0) || ms > ADDON_DELAY_MAX_MS)
    {
        snprintf(msg, sizeof(msg), "%s: the time must be %d to %d ms", fn,
                 periodic ? ADDON_EVERY_MIN_MS : 0, ADDON_DELAY_MAX_MS);
        be_raise(vm, "value_error", msg);
    }

    uint8_t slot = addon_slot_index(s);
    uint32_t id = addon_timers_add(addon_timers(), slot,
                                   addon_now_ms() + (int64_t)ms,
                                   periodic ? (uint32_t)ms : 0);

    if (id == 0)
    {
        snprintf(msg, sizeof(msg), "%s: no timer is free (%d per add-on, "
                 "%d in all)", fn, ADDON_TIMERS_PER_ADDON, ADDON_TIMERS_MAX);
        be_raise(vm, "value_error", msg);
    }

    remember(vm, id, 2);
    be_pushint(vm, (bint)id);
    be_return(vm);
}

static int b_every(bvm *vm)
{
    return add_timer(vm, true);
}

static int b_after(bvm *vm)
{
    return add_timer(vm, false);
}

static int b_cancel(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    bool gone = false;

    if (be_top(vm) >= 1 && be_isint(vm, 1) && be_toint(vm, 1) > 0)
    {
        uint32_t id = (uint32_t)be_toint(vm, 1);

        gone = addon_timers_cancel(addon_timers(), addon_slot_index(s), id);

        if (gone)
        {
            addon_bind_forget_timer(vm, id);
        }
    }

    be_pushbool(vm, gone);
    be_return(vm);
}

static em_kv_t value_kv(bvm *vm, const char *key)
{
    if (be_isint(vm, -1))
    {
        return em_kv_i64(key, (int64_t)be_toint(vm, -1));
    }

    if (be_isreal(vm, -1))
    {
        return em_kv_f64(key, (double)be_toreal(vm, -1));
    }

    if (be_isbool(vm, -1))
    {
        return em_kv_bool(key, be_tobool(vm, -1));
    }

    if (!be_isstring(vm, -1))
    {
        be_raise(vm, "type_error", "emit: a value is a number, a bool or "
                 "a text");
    }

    return em_kv_str(key, be_tostring(vm, -1)); /* 47 characters at most */
}

static void emit_values(bvm *vm)
{
    if (!be_ismapinstance(vm, 2))
    {
        be_raise(vm, "type_error", "emit: the values are a map");
    }

    be_getmember(vm, 2, ".p");
    be_pushiter(vm, -1);

    while (be_iter_hasnext(vm, -2))
    {
        be_iter_next(vm, -2); /* the key, then the value */

        if (s_ev.n >= EM_KV_MAX)
        {
            be_raise(vm, "value_error", "emit: 6 values at most");
        }

        const char *key = be_isstring(vm, -2)
                          ? addon_key_intern(addon_keys(), be_tostring(vm, -2),
                                             addon_slot_index(addon_vm_current()))
                          : NULL;

        if (key == NULL)
        {
            be_raise(vm, "value_error", "emit: a key is 1 to 15 of a-z, "
                     "0-9 and _ (16 different keys per add-on)");
        }

        s_ev.kv[s_ev.n++] = value_kv(vm, key);
        be_pop(vm, 2);
    }

    be_pop(vm, 2);
}

static bool declared(const addon_slot_t *s, const char *name)
{
    for (uint8_t i = 0; i < s->man.hooks.n_events; i++)
    {
        if (strcmp(s->man.hooks.event[i], name) == 0)
        {
            return true;
        }
    }

    return false;
}

static int b_emit(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "emit(name, {key: value})");
    }

    const char *name = be_tostring(vm, 1);

    if (!addon_event_name_ok(name))
    {
        be_raise(vm, "value_error", "emit: the name is 1 to 15 of a-z, 0-9, "
                 "_ and .");
    }

    if (!s->undeclared_warned && !declared(s, name))
    {
        /* still published (the event log shows it), but no rule can
           match it: said once a run */
        s->undeclared_warned = true;
        ESP_LOGW(TAG, "%s: emit(\"%s\"): not in the manifest's events, so "
                 "no rule can match it", s->man.id, name);
    }

    memset(&s_ev, 0, sizeof(s_ev));
    /* the source is the add-on's id, whatever it asks for */
    snprintf(s_ev.source, sizeof(s_ev.source), "%s", s->man.id);
    snprintf(s_ev.name, sizeof(s_ev.name), "%s", name);

    if (be_top(vm) >= 2 && !be_isnil(vm, 2))
    {
        emit_values(vm);
    }

    /* over its rate the event is dropped, never queued: the firmware's
       own events must not be pushed out of the queue */
    if (!addon_rate_take(&s->emit_rate, addon_now_ms()))
    {
        s->emit_dropped++;
        be_pushbool(vm, false);
        be_return(vm);
    }

    be_pushbool(vm, event_manager_publish(&s_ev) == ESP_OK);
    be_return(vm);
}

void addon_bind_register(bvm *vm)
{
    be_newmap(vm);
    be_setglobal(vm, ADDON_CB_MAP);
    be_pop(vm, 1);

    be_regfunc(vm, "log", b_log);
    be_regfunc(vm, "print", b_log);
    be_regfunc(vm, "millis", b_millis);
    be_regfunc(vm, "every", b_every);
    be_regfunc(vm, "after", b_after);
    be_regfunc(vm, "cancel", b_cancel);
    be_regfunc(vm, "emit", b_emit);
}
