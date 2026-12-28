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
 * @file script_engine_bind_action.c
 * @brief action(name, args) (2026-12-28): a script runs an action of the
 *        event manager, one that is registered with `any_task` (default
 *        deny; the add-on engine's actions have it). Moved out of
 *        script_engine_bind.c, which is over its size already.
 *
 *   action(name[, {key: value}]) -> true, or nil with one warning line
 *
 * The members of args are texts, ints, reals or bools; anything else
 * raises type_error. The cJSON is built here, passed to
 * event_manager_call_action() and deleted here.
 */
#include <stdio.h>
#include <string.h>

#include "berry.h"
#include "cJSON.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "event_manager.h"

#include "script_engine_action_core.h"
#include "script_engine_private.h"

/* The script runner is one task, so one counter serves all scripts. */
static se_action_rate_t s_rate;

/* One member of the map at the top of the stack (key at -2, value at -1)
   into @p obj. NULL: added; else the refusal. */
static const char *add_member(bvm *vm, cJSON *obj)
{
    if (!be_isstring(vm, -2))
    {
        return "action: the keys are texts";
    }

    const char *key = be_tostring(vm, -2);
    cJSON *item = NULL;

    if (be_isbool(vm, -1))
    {
        item = cJSON_CreateBool(be_tobool(vm, -1));
    }
    else if (be_isint(vm, -1))
    {
        item = cJSON_CreateNumber((double)be_toint(vm, -1));
    }
    else if (be_isreal(vm, -1))
    {
        item = cJSON_CreateNumber((double)be_toreal(vm, -1));
    }
    else if (be_isstring(vm, -1))
    {
        item = cJSON_CreateString(be_tostring(vm, -1));
    }
    else
    {
        return "action: a value is a text, a number or a bool";
    }

    if (item == NULL)
    {
        return "action: out of memory";
    }

    if (!cJSON_AddItemToObject(obj, key, item))
    {
        cJSON_Delete(item);
        return "action: out of memory";
    }

    return NULL;
}

int se_b_action(bvm *vm)
{
    se_check_budget(vm);

    int top = be_top(vm);

    if (top < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "action(name[, args])");
    }

    if (top >= 2 && !be_isnil(vm, 2) && !be_ismapinstance(vm, 2))
    {
        be_raise(vm, "type_error", "action: the args are a map");
    }

    const char *name = be_tostring(vm, 1);

    if (!se_action_rate_ok(&s_rate, (uint32_t)(esp_timer_get_time() / 1000)))
    {
        char limit[96];

        se_action_limit_warning(name, limit, sizeof(limit));
        ESP_LOGW("script_engine", "%s", limit);
        be_return_nil(vm);
    }

    /* Berry raises when the stack must grow: reserve what the walk below
       pushes (the map's data, the iterator, a key and a value) before the
       cJSON exists, so nothing after the allocation can raise */
    be_stack_require(vm, 16);

    cJSON *with = cJSON_CreateObject();
    const char *why = (with == NULL) ? "action: out of memory" : NULL;

    if (why == NULL && top >= 2 && be_ismapinstance(vm, 2))
    {
        be_getmember(vm, 2, ".p");
        be_pushiter(vm, -1);

        while (why == NULL && be_iter_hasnext(vm, -2))
        {
            be_iter_next(vm, -2);
            why = add_member(vm, with);
            be_pop(vm, 2);
        }

        be_pop(vm, 2);
    }

    if (why != NULL)
    {
        cJSON_Delete(with);             /* before the raise leaves this call */
        be_raise(vm, "type_error", why);    /* nothing here pushes: no leak */
    }

    esp_err_t err = event_manager_call_action(name, with);

    cJSON_Delete(with);

    if (err == ESP_OK)
    {
        be_pushbool(vm, true);
        be_return(vm);
    }

    char line[96];

    se_action_warning(name, err, line, sizeof(line));
    ESP_LOGW("script_engine", "%s", line);
    be_return_nil(vm);
}
