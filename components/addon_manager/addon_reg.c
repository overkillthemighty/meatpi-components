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
 * @file addon_reg.c
 * @brief The hooks' glue: an add-on's statuses, events, actions, values
 *        and settings registered at init (all or none), the readers the
 *        event_manager task calls, the actions on their way to addon_run,
 *        and what a stop clears.
 *
 * Who runs what:
 *  - init (main's task): addon_reg_hooks(), before the settings apply
 *    pass; the registries are written once and kept for good.
 *  - the event_manager task: addon_reg_status(), read_value() and
 *    addon_reg_action(). They never enter a VM and never wait beyond
 *    addon_lock() (a spinlock held for a copy): a status reads a bool,
 *    a value copies its cache, an action copies its arguments into the
 *    queue or is dropped and counted.
 *  - addon_run: the bindings write the caches (addon_bind_hooks.c), the
 *    queued actions run in their VM, a stop clears what the add-on left.
 *
 * A stop moves the add-on's generation on, under the lock, before its VM
 * is deleted: an action queued for the run that ended is dropped, not
 * handed to the next run.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "event_manager.h"
#include "settings_manager.h"

#include "addon_tramp.h"

static const char *TAG = "addon_manager";

typedef struct
{
    uint8_t slot;
    uint8_t idx;                /* in the add-on's manifest               */
} addon_ref_t;

static addon_ref_t s_st[ADDON_STATUSES_MAX] EXT_RAM_BSS_ATTR;
static uint8_t s_n_st EXT_RAM_BSS_ATTR;
static addon_ref_t s_act[ADDON_ACTIONS_MAX] EXT_RAM_BSS_ATTR;
static uint8_t s_n_act EXT_RAM_BSS_ATTR;
static addon_room_t s_used EXT_RAM_BSS_ATTR;     /* the engine's totals   */
static addon_actq_t s_actq EXT_RAM_BSS_ATTR;
static addon_act_msg_t s_run_msg EXT_RAM_BSS_ATTR; /* addon_run's copy    */

static const char ADDON_EVENT_DESC[] = "an event of an add-on (its manifest "
                                       "declares it)";

/* ---- the readers (the event_manager task) -------------------------------- */

bool addon_reg_status(uint8_t k)
{
    bool on = false;

    addon_lock();

    if (k < s_n_st)
    {
        on = addon_slot(s_st[k].slot)->status_on[s_st[k].idx];
    }

    addon_unlock();
    return on;
}

/** The prefix reader of every add-on: @p name is "<id>.<value>". */
static esp_err_t read_value(const char *name, char *out, size_t len)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (!s->hooked)
        {
            continue;
        }

        int v = addon_value_index(&s->man.hooks, s->man.id, name);

        if (v < 0)
        {
            continue;
        }

        addon_val_t copy;

        addon_lock();
        copy = s->val[v];
        addon_unlock();
        return addon_val_render(&copy, out, len);
    }

    return ESP_ERR_NOT_FOUND;
}

esp_err_t addon_reg_action(uint8_t k, const cJSON *with)
{
    addon_act_msg_t m;
    esp_err_t err = ESP_OK;
    bool was_empty = false;

    if (k >= s_n_act)
    {
        return ESP_ERR_INVALID_STATE;
    }

    addon_slot_t *s = addon_slot(s_act[k].slot);

    memset(&m, 0, sizeof(m));
    m.slot = s_act[k].slot;
    m.action = s_act[k].idx;
    m.n = (uint8_t)addon_args_from_json(with, m.args, ADDON_ARGS_MAX);

    addon_lock();

    if (!s->live)
    {
        err = ESP_ERR_INVALID_STATE;    /* starting, stopping, stopped,
                                           crashed, disabled              */
    }
    else if ((s->handlers & (1u << m.action)) == 0)
    {
        s->actions_dropped++;           /* on_action() not called (yet)   */
        err = ESP_ERR_NOT_FOUND;
    }
    else
    {
        m.gen = s->gen;
        was_empty = (s_actq.n == 0);

        if (!addon_actq_push(&s_actq, &m))
        {
            s->actions_dropped++;       /* the queue is full: never wait  */
            err = ESP_ERR_NO_MEM;
        }
    }

    addon_unlock();

    if (err == ESP_OK && was_empty)
    {
        addon_wake();
    }

    return err;
}

/* ---- addon_run ----------------------------------------------------------- */

bool addon_reg_actions_waiting(void)
{
    addon_lock();

    bool any = s_actq.n > 0;

    addon_unlock();
    return any;
}

void addon_reg_run_actions(bool (*stop_waits)(void))
{
    for (int k = 0; k < ADDON_ACTQ_LEN && !stop_waits(); k++)
    {
        addon_lock();

        bool got = addon_actq_pop(&s_actq, &s_run_msg);

        addon_unlock();

        if (!got)
        {
            return;
        }

        addon_slot_t *s = addon_slot(s_run_msg.slot);

        /* the run it was queued for ended meanwhile */
        if (s->vm == NULL || s->gen != s_run_msg.gen)
        {
            addon_lock();
            s->actions_dropped++;
            addon_unlock();
            continue;
        }

        addon_reason_t why = addon_vm_action(s, &s_run_msg);

        if (why != ADDON_REASON_NONE)
        {
            addon_crash(s, why);
        }
    }
}

void addon_reg_stopped(addon_slot_t *s)
{
    bool was_on[ADDON_STATUSES_PER_ADDON];
    uint8_t n = s->man.hooks.n_status;

    /* one step: from here an action answers ESP_ERR_INVALID_STATE, and one
       still queued for the run that ends is dropped (and counted) when
       addon_run takes it, its generation being old. Nothing is compacted
       here: the lock is a spinlock, held for a few bytes only */
    addon_lock();
    s->live = false;
    s->gen++;
    s->handlers = 0;
    memcpy(was_on, s->status_on, sizeof(was_on));
    memset(s->status_on, 0, sizeof(s->status_on));
    memset(s->val, 0, sizeof(s->val));
    addon_unlock();

    for (uint8_t i = 0; i < n; i++)
    {
        if (was_on[i])
        {
            event_manager_status_changed(s->man.hooks.status[i].id);
        }
    }
}

/* ---- registration (init) -------------------------------------------------- */

static void engine_room(addon_room_t *room)
{
    event_manager_room_t em;
    size_t used = 0;
    size_t cap = 0;

    event_manager_room(&em);
    settings_manager_capacity(&used, &cap);

    *room = (addon_room_t)
    {
        .sources = em.sources, .actions = em.actions, .values = em.values,
        .statuses = em.statuses,
        .settings = (uint16_t)((cap > used) ? cap - used : 0),
    };

    addon_room_t engine =
    {
        .sources = (uint16_t)(ADDON_SOURCES_MAX - s_used.sources),
        .actions = (uint16_t)(ADDON_ACTIONS_MAX - s_used.actions),
        .values = (uint16_t)(ADDON_PREFIXES_MAX - s_used.values),
        .statuses = (uint16_t)(ADDON_STATUSES_MAX - s_used.statuses),
        .settings = ADDON_MAX,
    };

    addon_room_min(room, &engine);
}

/** A name of the add-on's that the firmware uses: refused. */
static bool names_free(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;

    if (event_manager_name_used(s->man.id))
    {
        snprintf(s->detail, sizeof(s->detail), "the id %s is taken by the "
                 "firmware", s->man.id);
        return false;
    }

    for (uint8_t i = 0; i < h->n_status; i++)
    {
        if (strcmp(h->status[i].id, s->man.id) != 0 &&
            event_manager_name_used(h->status[i].id))
        {
            snprintf(s->detail, sizeof(s->detail), "status %s is taken by "
                     "the firmware", h->status[i].id);
            return false;
        }
    }

    return true;
}

static void register_events(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;

    for (uint8_t i = 0; i < h->n_events; i++)
    {
        /* copied by value; the strings live in the slot for good */
        em_source_decl_t d =
        {
            .source = s->man.id, .name = h->event[i],
            .description = (s->man.name[0] != '\0') ? s->man.name
                                                    : ADDON_EVENT_DESC,
        };

        if (event_manager_declare_source(&d) != ESP_OK)
        {
            ESP_LOGE(TAG, "%s: event %s not declared", s->man.id, h->event[i]);
        }
    }
}

static void register_statuses(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;

    for (uint8_t i = 0; i < h->n_status; i++)
    {
        uint8_t k = s_n_st;

        if (event_manager_register_status(h->status[i].id, h->status[i].label,
                                          addon_tramp_status(k)) != ESP_OK)
        {
            ESP_LOGE(TAG, "%s: status %s not registered", s->man.id,
                     h->status[i].id);
            continue;
        }

        s_st[k] = (addon_ref_t) { addon_slot_index(s), i };
        s_n_st++;
    }
}

static void register_actions(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;

    for (uint8_t i = 0; i < h->n_actions; i++)
    {
        uint8_t k = s_n_act;

        (void)addon_hook_name(s->act_name[i], sizeof(s->act_name[i]),
                              s->man.id, h->action[i].name);

        /* inline (not blocking): run() only queues the call for addon_run */
        em_action_t a =
        {
            .name = s->act_name[i],
            .params_schema = "{\"type\":\"object\"}",
            .run = addon_tramp_action(k),
        };

        if (event_manager_register_action(&a) != ESP_OK)
        {
            ESP_LOGE(TAG, "%s: action %s not registered", s->man.id,
                     s->act_name[i]);
            continue;
        }

        s_act[k] = (addon_ref_t) { addon_slot_index(s), i };
        s_n_act++;
    }
}

bool addon_reg_hooks(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;
    addon_room_t room;
    addon_room_t need;

    if (!names_free(s))
    {
        return false;
    }

    engine_room(&room);

    if (!addon_hooks_fit(h, &room, s->detail, sizeof(s->detail)))
    {
        return false;
    }

    /* settings first: the one registration that can still fail (it is
       refused once the settings apply pass ran), and then nothing else is
       registered */
    esp_err_t err = addon_settings_register(s);

    if (err != ESP_OK)
    {
        snprintf(s->detail, sizeof(s->detail), "its settings were refused "
                 "(%s)", esp_err_to_name(err));
        return false;
    }

    register_events(s);
    register_statuses(s);
    register_actions(s);

    if (h->n_values > 0)
    {
        snprintf(s->vprefix, sizeof(s->vprefix), "%s.", s->man.id);

        if (event_manager_register_value(s->vprefix, read_value) != ESP_OK)
        {
            ESP_LOGE(TAG, "%s: its values not registered", s->man.id);
        }
    }

    addon_hooks_need(h, &need);
    s_used.sources += need.sources;
    s_used.actions += need.actions;
    s_used.values += need.values;
    s_used.statuses += need.statuses;
    s_used.settings += need.settings;
    s->hooked = true;

    if (need.sources + need.actions + need.values + need.statuses +
        need.settings > 0)
    {
        ESP_LOGI(TAG, "%s offers %u status(es), %u event(s), %u action(s), "
                 "%u value(s), %u setting(s)", s->man.id, h->n_status,
                 h->n_events, h->n_actions, h->n_values, h->n_settings);
    }

    return true;
}

/* ---- GET /api/addons ------------------------------------------------------- */

void addon_reg_view(uint8_t i, addon_hooks_view_t *out)
{
    addon_slot_t *s = addon_slot(i);
    const addon_hooks_t *h = &s->man.hooks;

    memset(out, 0, sizeof(*out));

    if (!s->hooked)
    {
        return;
    }

    out->hooked = true;
    out->n_status = h->n_status;
    out->n_actions = h->n_actions;
    out->n_values = h->n_values;
    memcpy(out->status, h->status, sizeof(out->status));
    memcpy(out->value, h->value, sizeof(out->value));
    memcpy(out->action, s->act_name, sizeof(out->action));

    for (uint8_t a = 0; a < h->n_actions; a++)
    {
        memcpy(out->action_label[a], h->action[a].label,
               sizeof(out->action_label[a]));
    }

    snprintf(out->settings, sizeof(out->settings), "%s",
             addon_settings_name(i));

    addon_lock();
    memcpy(out->status_on, s->status_on, sizeof(out->status_on));
    memcpy(out->val, s->val, sizeof(out->val));

    for (uint8_t a = 0; a < h->n_actions; a++)
    {
        out->handler[a] = (s->handlers & (1u << a)) != 0;
    }

    out->actions_dropped = s->actions_dropped;
    addon_unlock();
}
