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
 * @file addon_bind_publish.c
 * @brief The `publish` permission's bindings (2026-12-29), registered in a
 *        VM only when the manifest grants it.
 *
 *   publish(name, value[, unit[, ttl_s]]) -> bool   a number into the
 *                 car-value table (autopid_set_script_value()): the HA
 *                 push, MQTT, the logger, the dashboard, rules. ttl_s 1 to
 *                 86400, 300 by default (an add-on's value always expires).
 *   unpublish(name) -> bool                         the value goes now
 *
 * The values share the names scripts' `setvalue()` has (owner SCRIPT, up to
 * the autopid setting `script_values_max`, default 18).
 * The names an add-on published are listed in its slot and cleared when it
 * stops, crashes or is disabled (addon_pub_release(), on addon_run), so
 * HA sees them go unavailable at once. A name a script set again meanwhile
 * belongs to the last setter; it is cleared too, and a script that keeps
 * calling sets it back. The calls (publish and unpublish together) are
 * limited to 10 a second per add-on (bursts of 20); past that a call answers
 * false and is counted, and one W line says how many (the first time, then
 * once a minute at most). Both W lines (over the rate, and an unpublish of a
 * name not its own) are limited that way and bypass addon_warn's 10 a run.
 */
#include "addon_publish.h"

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "autopid.h"
#include "berry.h"

static const char *TAG = "addon_manager";

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

static double number_arg(bvm *vm, int idx)
{
    if (be_isint(vm, idx))
    {
        return (double)be_toint(vm, idx);
    }

    if (be_isreal(vm, idx))
    {
        return (double)be_toreal(vm, idx);
    }

    be_raise(vm, "type_error", ADDON_PUB_USAGE);
    return 0.0;
}

static addon_pub_t *pub_of(addon_slot_t *s)
{
    if (s->pub == NULL)
    {
        s->pub = heap_caps_calloc(1, sizeof(addon_pub_t), MALLOC_CAP_SPIRAM);
    }

    return (addon_pub_t *)s->pub;
}

static bool pub_live(const char *name)
{
    return autopid_get_value(name, NULL, NULL) == ESP_OK;
}

/* 2026-12-30: the add-on whose names are cleared (the clear callbacks take a
 * name only). Set and used on addon_run alone, right before each call. */
static const char *s_clear_id;

/* Its own value of @p name, nobody else's (autopid_clear_addon_value). Used
 * for a name dropped from a full list (its add-on could not unpublish it any
 * more) and for every name at its stop. */
static esp_err_t pub_drop(const char *name)
{
    return autopid_clear_addon_value(s_clear_id, name);
}

/* The call is over the rate: false is answered; a W line when due. The
 * line is already limited to one a minute, so it does not go through
 * addon_warn (10 a run, with the other notes): it would be dropped there
 * with its count gone. Same format as addon_warn's (2026-12-29). */
static void over_rate(addon_slot_t *s, addon_pub_t *p, const char *what)
{
    char line[ADDON_PUB_NAME_LEN + 100];

    if (addon_pub_over_rate(p, addon_now_ms(), what, line, sizeof(line)))
    {
        ESP_LOGW(TAG, "%s: %s", s->man.id, line);
    }
}

static int b_publish(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    int top = be_top(vm);
    uint32_t ttl = ADDON_PUB_TTL_DEFAULT;
    const char *unit = NULL;

    if (top < 2 || top > 4 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", ADDON_PUB_USAGE);
    }

    double value = number_arg(vm, 2);

    if (top >= 3 && !be_isnil(vm, 3))
    {
        if (!be_isstring(vm, 3))
        {
            be_raise(vm, "type_error", ADDON_PUB_USAGE);
        }

        unit = be_tostring(vm, 3);
    }

    if (top >= 4 && !be_isnil(vm, 4) &&
        !addon_pub_ttl(number_arg(vm, 4), &ttl))
    {
        be_raise(vm, "value_error", ADDON_PUB_TTL_SENTENCE);
    }

    if (!addon_pub_unit_ok(unit))
    {
        be_raise(vm, "value_error", "publish: a unit is 7 characters at most");
    }

    const char *name = be_tostring(vm, 1);
    addon_pub_t *p = pub_of(s);

    if (p == NULL || !addon_rate_take(&p->rate, addon_now_ms()))
    {
        if (p != NULL)
        {
            over_rate(s, p, "publish");
        }

        be_pushbool(vm, false);
        be_return(vm);
    }

    esp_err_t err = autopid_set_addon_value(s->man.id, name, unit, value, ttl);

    if (err != ESP_OK)
    {
        char line[ADDON_PUB_NAME_LEN + 100];

        addon_pub_refusal(err, name, line, sizeof(line));
        addon_warn(s, "%s", line);
    }
    else
    {
        s_clear_id = s->man.id;
        addon_pub_note(p, name, pub_live, pub_drop);
    }

    be_pushbool(vm, err == ESP_OK);
    be_return(vm);
}

static int b_unpublish(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) != 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "unpublish(name)");
    }

    const char *name = be_tostring(vm, 1);
    addon_pub_t *p = pub_of(s);
    bool ok = false;

    if (p == NULL)
    {
        /* no memory for the list: nothing can be owned */
    }
    else if (!addon_rate_take(&p->rate, addon_now_ms()))
    {
        over_rate(s, p, "unpublish");
    }
    else if (!addon_pub_has(p, name))
    {
        char line[ADDON_PUB_NAME_LEN + 100];

        /* one such line a minute, the rest counted into the next */
        if (addon_pub_unpublish_refused(p, addon_now_ms(), name, line,
                                        sizeof(line)))
        {
            ESP_LOGW(TAG, "%s: %s", s->man.id, line);
        }
    }
    else
    {
        ok = autopid_clear_addon_value(s->man.id, name) == ESP_OK;
        (void)addon_pub_forget(p, name);
    }

    be_pushbool(vm, ok);
    be_return(vm);
}

void addon_bind_publish_register(bvm *vm)
{
    be_regfunc(vm, "publish", b_publish);
    be_regfunc(vm, "unpublish", b_unpublish);
}

void addon_pub_release(addon_slot_t *s)
{
    if (s->pub != NULL)
    {
        s_clear_id = s->man.id;
        (void)addon_pub_clear_all((addon_pub_t *)s->pub, pub_drop);
        heap_caps_free(s->pub);
        s->pub = NULL;
    }
}
