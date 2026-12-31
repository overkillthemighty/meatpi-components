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
 * @file script_engine_ext.c
 * @brief Text bindings other components register, and value(name)
 *        (2026-12-09, research build).
 *
 * A component adds a Berry function that takes one or two strings and
 * answers with a string, without script_engine depending on it and without
 * Berry types in the public header: script_engine_register_text_binding().
 *
 * value(name) reads any pull value the rules' templates see
 * ("autopid.SOC", "battery.voltage", "time.iso"): the string, or nil when
 * nothing provides it.
 *
 * setvalue(name, value[, unit[, ttl_s]]) / clearvalue(name) (2026-12-16) put a
 * script's number among the AutoPID values, where it expires after ttl_s.
 * value_age_s(name) is how long ago an "autopid.NAME" value was updated.
 */
#include <stdio.h>
#include <string.h>

#include "berry.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "autopid.h"
#include "event_manager.h"

#include "script_engine.h"
#include "script_engine_private.h"
#include "script_engine_value_core.h"

#define SE_EXT_MAX   6
#define SE_EXT_OUT   256

typedef struct
{
    char name[24];
    script_engine_text_fn_t fn;
} se_ext_t;

static se_ext_t s_ext[SE_EXT_MAX];
static int s_n_ext;

esp_err_t script_engine_register_text_binding(const char *name,
                                              script_engine_text_fn_t fn)
{
    if (name == NULL || fn == NULL || strlen(name) >= sizeof(s_ext[0].name))
    {
        return ESP_ERR_INVALID_ARG;
    }
    if (s_n_ext >= SE_EXT_MAX)
    {
        return ESP_ERR_NO_MEM;
    }
    snprintf(s_ext[s_n_ext].name, sizeof(s_ext[0].name), "%s", name);
    s_ext[s_n_ext].fn = fn;
    s_n_ext++;
    return ESP_OK;
}

/* name([a [, b]]) -> the answer string, true when the answer is empty, nil
 * on an error; a missing argument reaches the function as NULL */
static int call_ext(bvm *vm, int i)
{
    se_check_budget(vm);

    int top = be_top(vm);

    if (i >= s_n_ext || (top >= 1 && !be_isstring(vm, 1)) ||
        (top >= 2 && !be_isstring(vm, 2)))
    {
        be_raise(vm, "type_error", "expects (), (text) or (text, text)");
    }

    char out[SE_EXT_OUT];
    out[0] = '\0';
    esp_err_t err = s_ext[i].fn(top >= 1 ? be_tostring(vm, 1) : NULL,
                                top >= 2 ? be_tostring(vm, 2) : NULL,
                                out, sizeof(out));
    if (err != ESP_OK)
    {
        be_pushnil(vm);
    }
    else if (out[0] != '\0')
    {
        be_pushstring(vm, out);
    }
    else
    {
        be_pushbool(vm, true);
    }
    be_return(vm);
}

static int b_ext0(bvm *vm) { return call_ext(vm, 0); }
static int b_ext1(bvm *vm) { return call_ext(vm, 1); }
static int b_ext2(bvm *vm) { return call_ext(vm, 2); }
static int b_ext3(bvm *vm) { return call_ext(vm, 3); }
static int b_ext4(bvm *vm) { return call_ext(vm, 4); }
static int b_ext5(bvm *vm) { return call_ext(vm, 5); }

static const bntvfunc TRAMPOLINES[SE_EXT_MAX] =
{
    b_ext0, b_ext1, b_ext2, b_ext3, b_ext4, b_ext5,
};

/* value("autopid.SOC") -> "71.5", or nil */
static int b_value(bvm *vm)
{
    se_check_budget(vm);

    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "value(name)");
    }

    char out[64];
    if (event_manager_value_read(be_tostring(vm, 1), out, sizeof(out), NULL) == ESP_OK &&
        strcmp(out, "null") != 0)
    {
        be_pushstring(vm, out);
    }
    else
    {
        be_pushnil(vm);
    }
    be_return(vm);
}

/* The script runner is one task, so one counter serves all scripts. */
static se_setvalue_rate_t s_set_rate;

/* setvalue(name, value[, unit[, ttl_s]]) -> true, or false when autopid
 * refused it (one warning line names the reason: scripts run on timers and
 * keep going). A wrong type raises, like value(). 2026-12-16. Over 64 calls a
 * second it returns false with one line a window (2026-12-30). */
static int b_setvalue(bvm *vm)
{
    se_check_budget(vm);

    int top = be_top(vm);

    if (top < 2 || top > 4 || !be_isstring(vm, 1) ||
        !(be_isint(vm, 2) || be_isreal(vm, 2)) ||
        (top >= 3 && !be_isstring(vm, 3) && !be_isnil(vm, 3)) ||
        (top == 4 && !be_isint(vm, 4) && !be_isreal(vm, 4)))
    {
        be_raise(vm, "type_error", "setvalue(name, value[, unit[, ttl_s]])");
    }

    uint32_t ttl = SE_SETVALUE_TTL_DEFAULT;

    if (top == 4)
    {
        /* 60 and 60.0 alike; a fraction is cut to whole seconds, and a
           negative or huge real is kept out of range before the cast */
        long long t = (long long)be_toint(vm, 4);

        if (be_isreal(vm, 4))
        {
            breal r = be_toreal(vm, 4);
            t = (r < 0) ? -1 : (r > 86400) ? 86400 : (long long)r;
        }
        const char *why = se_setvalue_ttl_check(t, &ttl);

        if (why != NULL)
        {
            be_raise(vm, "value_error", why);
        }
    }

    /* 2026-12-30: 64 calls a second, all scripts together; one line a window */
    bool warn = false;

    if (!se_setvalue_rate_ok(&s_set_rate, (uint32_t)(esp_timer_get_time() / 1000),
                             &warn))
    {
        if (warn)
        {
            char limit[96];

            se_setvalue_limit_warning(be_tostring(vm, 1), limit, sizeof(limit));
            ESP_LOGW("script_engine", "%s", limit);
        }

        be_pushbool(vm, false);
        be_return(vm);
    }

    double v = be_isint(vm, 2) ? (double)be_toint(vm, 2) : be_toreal(vm, 2);
    esp_err_t err = autopid_set_script_value(
        be_tostring(vm, 1), (top >= 3 && be_isstring(vm, 3)) ? be_tostring(vm, 3) : "",
        v, ttl);

    be_pushbool(vm, err == ESP_OK);
    be_return(vm);
}

/* value_age_s("autopid.SOC_D") -> seconds since the value was last updated
 * (a real, millisecond steps), or nil: no "autopid." prefix, no such value,
 * no sample yet, or it expired. Polled and script/system values alike.
 * 2026-12-16 */
static int b_value_age_s(bvm *vm)
{
    se_check_budget(vm);

    if (be_top(vm) != 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "value_age_s(name)");
    }

    const char *name = se_autopid_name(be_tostring(vm, 1));
    double v = 0;
    int64_t ts_us = 0;
    double age = 0;

    if (name != NULL && autopid_get_value(name, &v, &ts_us) == ESP_OK &&
        se_value_age_s(ts_us, esp_timer_get_time(), &age))
    {
        be_pushreal(vm, (breal)age);
    }
    else
    {
        be_pushnil(vm);
    }
    be_return(vm);
}

/* clearvalue(name) -> true when a script value of that name was removed */
static int b_clearvalue(bvm *vm)
{
    se_check_budget(vm);

    if (be_top(vm) != 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "clearvalue(name)");
    }

    be_pushbool(vm, autopid_clear_script_value(be_tostring(vm, 1)) == ESP_OK);
    be_return(vm);
}

static void reg(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setglobal(vm, name);
    be_pop(vm, 1);
}

void se_ext_bindings_register(bvm *vm)
{
    reg(vm, "value", b_value);
    reg(vm, "setvalue", b_setvalue);
    reg(vm, "clearvalue", b_clearvalue);
    reg(vm, "value_age_s", b_value_age_s);
    se_led_bindings_register(vm);
    for (int i = 0; i < s_n_ext; i++)
    {
        reg(vm, s_ext[i].name, TRAMPOLINES[i]);
    }
}
