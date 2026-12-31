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
 * @file addon_hooks.c
 * @brief PURE: the hooks' core. What an add-on asks of the registries and
 *        whether it fits as a whole, the names it registers under, its
 *        values as readers see them, a rule's `with` as the handler's
 *        arguments, and the queue of actions on their way to addon_run.
 *        Host-tested; the glue (addon_reg.c) holds the lock around the
 *        caches and the queue.
 */
#include "addon_manager_private.h"

#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

/* ---- what fits ------------------------------------------------------------ */

void addon_hooks_need(const addon_hooks_t *h, addon_room_t *need)
{
    need->sources = h->n_events;
    need->actions = h->n_actions;
    need->values = (h->n_values > 0) ? 1 : 0;
    need->statuses = h->n_status;
    need->settings = (h->n_settings > 0) ? 1 : 0;
}

bool addon_hooks_fit(const addon_hooks_t *h, const addon_room_t *room,
                     char *err, size_t err_len)
{
    addon_room_t need;

    addon_hooks_need(h, &need);

    const struct
    {
        const char *what;
        uint16_t    free;
        uint16_t    asks;
    } rows[] =
    {
        { "statuses", room->statuses, need.statuses },
        { "events", room->sources, need.sources },
        { "actions", room->actions, need.actions },
        { "values", room->values, need.values },
        { "settings", room->settings, need.settings },
    };

    for (size_t i = 0; i < sizeof(rows) / sizeof(rows[0]); i++)
    {
        if (rows[i].asks > rows[i].free)
        {
            if (err != NULL && err_len > 0)
            {
                snprintf(err, err_len, "%s: the firmware has room for %u "
                         "more, this asks for %u", rows[i].what,
                         (unsigned)rows[i].free, (unsigned)rows[i].asks);
            }

            return false;
        }
    }

    return true;
}

void addon_room_min(addon_room_t *a, const addon_room_t *b)
{
    a->sources = (b->sources < a->sources) ? b->sources : a->sources;
    a->actions = (b->actions < a->actions) ? b->actions : a->actions;
    a->values = (b->values < a->values) ? b->values : a->values;
    a->statuses = (b->statuses < a->statuses) ? b->statuses : a->statuses;
    a->settings = (b->settings < a->settings) ? b->settings : a->settings;
}

/* ---- names ---------------------------------------------------------------- */

bool addon_hook_name(char *out, size_t len, const char *id, const char *name)
{
    int w = snprintf(out, len, "%s.%s", id, name);

    return w > 0 && (size_t)w < len;
}

int addon_value_index(const addon_hooks_t *h, const char *id,
                      const char *full)
{
    size_t n = strlen(id);

    if (full == NULL || strncmp(full, id, n) != 0 || full[n] != '.')
    {
        return -1;
    }

    for (uint8_t i = 0; i < h->n_values; i++)
    {
        if (strcmp(full + n + 1, h->value[i].name) == 0)
        {
            return i;
        }
    }

    return -1;
}

/* ---- values ---------------------------------------------------------------- */

esp_err_t addon_val_render(const addon_val_t *v, char *out, size_t len)
{
    if (out == NULL || len == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    switch (v->type)
    {
        case ADDON_VAL_INT:
            snprintf(out, len, "%" PRId64, v->v.i);
            return ESP_OK;
        case ADDON_VAL_REAL:
            snprintf(out, len, "%.10g", v->v.f);
            return ESP_OK;
        case ADDON_VAL_BOOL:
            snprintf(out, len, "%s", v->v.b ? "true" : "false");
            return ESP_OK;
        case ADDON_VAL_STR:
            snprintf(out, len, "%s", v->v.s);
            return ESP_OK;
        default:
            return ESP_ERR_NOT_FOUND;
    }
}

/* ---- a rule's `with` --------------------------------------------------------- */

/* The bytes of @p s to keep in @p room (NUL not counted): whole UTF-8
   characters only. */
static size_t utf8_cut(const char *s, size_t room)
{
    size_t len = strlen(s);

    if (len <= room)
    {
        return len;
    }

    while (room > 0 && ((unsigned char)s[room] & 0xC0) == 0x80)
    {
        room--;                         /* s[room] continues a character */
    }

    return room;
}

size_t addon_args_from_json(const cJSON *with, addon_arg_t *out, size_t max,
                            char *pool, size_t pool_len)
{
    size_t n = 0;
    size_t used = 0;
    const cJSON *it = NULL;

    if (!cJSON_IsObject(with))
    {
        return 0;
    }

    cJSON_ArrayForEach(it, with)
    {
        if (n >= max)
        {
            break;
        }

        if (it->string == NULL || strlen(it->string) >= ADDON_KEY_LEN)
        {
            continue;
        }

        addon_arg_t *a = &out[n];

        memset(a, 0, sizeof(*a));

        if (cJSON_IsString(it) && it->valuestring != NULL)
        {
            if (used >= pool_len)
            {
                continue;               /* no room, not even a NUL */
            }

            size_t room = pool_len - used - 1;

            if (room > ADDON_ARG_TEXT_MAX)
            {
                room = ADDON_ARG_TEXT_MAX;
            }

            size_t keep = utf8_cut(it->valuestring, room);

            memcpy(pool + used, it->valuestring, keep);
            pool[used + keep] = '\0';
            a->type = ADDON_VAL_STR;
            a->v.off = (uint16_t)used;
            used += keep + 1;
        }
        else if (cJSON_IsBool(it))
        {
            a->type = ADDON_VAL_BOOL;
            a->v.b = cJSON_IsTrue(it);
        }
        else if (cJSON_IsNumber(it))
        {
            double d = it->valuedouble;

            /* within +-2^53 a whole number is exact as an integer */
            if (d == floor(d) && fabs(d) <= 9007199254740992.0)
            {
                a->type = ADDON_VAL_INT;
                a->v.i = (int64_t)d;
            }
            else
            {
                a->type = ADDON_VAL_REAL;
                a->v.f = d;
            }
        }
        else
        {
            continue; /* an object, a list or null */
        }

        snprintf(a->key, sizeof(a->key), "%s", it->string);
        n++;
    }

    return n;
}

/* ---- the action queue ---------------------------------------------------------- */

int addon_actq_claim(addon_actq_t *q)
{
    if (q->n >= ADDON_ACTQ_LEN)
    {
        return -1;
    }

    int idx = (q->head + q->n) % ADDON_ACTQ_LEN;

    q->state[idx] = ADDON_ACTQ_FILLING;
    q->n++;
    return idx;
}

bool addon_actq_commit(addon_actq_t *q, int idx)
{
    q->state[idx] = ADDON_ACTQ_READY;
    return idx == q->head;
}

int addon_actq_take(addon_actq_t *q)
{
    if (!addon_actq_ready(q))
    {
        return -1;
    }

    q->state[q->head] = ADDON_ACTQ_TAKING;
    return q->head;
}

void addon_actq_release(addon_actq_t *q)
{
    if (q->n == 0 || q->state[q->head] != ADDON_ACTQ_TAKING)
    {
        return;
    }

    q->state[q->head] = ADDON_ACTQ_FREE;
    q->head = (uint8_t)((q->head + 1) % ADDON_ACTQ_LEN);
    q->n--;
}

bool addon_actq_ready(const addon_actq_t *q)
{
    return q->n > 0 && q->state[q->head] == ADDON_ACTQ_READY;
}

/* ---- a run of the add-on ------------------------------------------------------- */

void addon_hs_start(addon_hstate_t *hs)
{
    hs->live = true;
}

esp_err_t addon_hs_enqueue(addon_hstate_t *hs, addon_actq_t *q, uint8_t slot,
                           uint8_t action, int *idx)
{
    if (!hs->live)
    {
        return ESP_ERR_INVALID_STATE;   /* starting, stopping, stopped,
                                           crashed, disabled              */
    }

    if (action >= ADDON_ACTIONS_PER_ADDON ||
        (hs->handlers & (1u << action)) == 0)
    {
        hs->actions_dropped++;          /* on_action() not called (yet)   */
        return ESP_ERR_NOT_FOUND;
    }

    int i = addon_actq_claim(q);

    if (i < 0)
    {
        hs->actions_dropped++;          /* the queue is full: never wait  */
        return ESP_ERR_NO_MEM;
    }

    q->q[i].slot = slot;
    q->q[i].action = action;
    q->q[i].gen = hs->gen;
    q->q[i].n = 0;
    *idx = i;
    return ESP_OK;
}

bool addon_hs_current(addon_hstate_t *hs, uint32_t gen, bool has_vm)
{
    if (!has_vm || gen != hs->gen)
    {
        hs->actions_dropped++;          /* the run it was meant for ended */
        return false;
    }

    return true;
}

bool addon_hs_set_status(addon_hstate_t *hs, uint8_t i, bool on)
{
    if (i >= ADDON_STATUSES_PER_ADDON || hs->status_on[i] == on)
    {
        return false;
    }

    hs->status_on[i] = on;
    return true;
}

uint8_t addon_hs_stop(addon_hstate_t *hs, uint8_t n_status, uint8_t *hint)
{
    uint8_t n = 0;

    hs->live = false;
    hs->gen++;
    hs->handlers = 0;

    for (uint8_t i = 0; i < ADDON_STATUSES_PER_ADDON; i++)
    {
        if (hs->status_on[i] && i < n_status)
        {
            hint[n++] = i;
        }

        hs->status_on[i] = false;
    }

    /* the type alone: a reader sees a missing value (a byte a value) */
    for (uint8_t i = 0; i < ADDON_VALUES_PER_ADDON; i++)
    {
        hs->val[i].type = ADDON_VAL_NONE;
    }

    return n;
}

/* ---- settings ------------------------------------------------------------------- */

const char *addon_setting_default_str(const addon_hooks_t *h,
                                      const addon_setting_decl_t *d)
{
    if (!addon_set_is_text(d->type) || d->def_off >= ADDON_SET_DEFS_LEN)
    {
        return "";
    }

    return &h->defs[d->def_off];
}

void addon_setval_default(const addon_hooks_t *h,
                          const addon_setting_decl_t *d, addon_setval_t *out)
{
    out->i = d->def_int;
    out->b = d->def_bool;

    if (out->s != NULL && addon_set_is_text(d->type))
    {
        snprintf(out->s, (size_t)d->max_len + 1, "%s",
                 addon_setting_default_str(h, d));
    }
}

size_t addon_settings_text_size(const addon_hooks_t *h)
{
    size_t n = 0;

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        if (addon_set_is_text(h->setting[k].type))
        {
            n += (size_t)h->setting[k].max_len + 1;
        }
    }

    return n;
}

size_t addon_settings_json_worst(const addon_hooks_t *h)
{
    size_t n = 2;                               /* {} */

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        const addon_setting_decl_t *d = &h->setting[k];

        n += strlen(d->key) + 4;                /* "key": and a comma */

        switch (d->type)
        {
        case ADDON_SET_STRING:
        case ADDON_SET_BLE_DEVICE:
            n += 2 + 2 * (size_t)d->max_len;
            break;
        case ADDON_SET_BOOL:
            n += 5;                             /* false */
            break;
        default:
            n += 11;                            /* -2147483648 */
            break;
        }
    }

    return n;
}
