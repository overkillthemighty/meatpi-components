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
 * @file addon_manifest_hooks.c
 * @brief PURE: the manifest's hook keys (statuses, events, actions,
 *        values, settings), read by the same scanner as the rest of the
 *        manifest: nothing is allocated. Host-tested.
 *
 * Every key is optional. A list that is too long, a name that breaks the
 * rules or a name given twice refuses the whole manifest with one
 * sentence, as every other key does.
 */
#include "addon_manager_private.h"

#include <math.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#define ITEM_DEPTH 3    /* the manifest, a list, an item: its values */

static esp_err_t refusef(addon_js_t *j, const char *fmt, ...)
{
    if (j->err != NULL && j->err_len > 0)
    {
        va_list ap;

        va_start(ap, fmt);
        vsnprintf(j->err, j->err_len, fmt, ap);
        va_end(ap);
    }

    return ESP_ERR_INVALID_ARG;
}

bool addon_hook_name_ok(const char *name)
{
    return addon_id_ok(name);
}

bool addon_status_id_ok(const char *id, const char *sid)
{
    size_t n = (id != NULL) ? strlen(id) : 0;

    if (n == 0 || !addon_id_ok(sid))
    {
        return false;
    }

    return strcmp(sid, id) == 0 ||
           (strncmp(sid, id, n) == 0 && sid[n] == '_' && sid[n + 1] != '\0');
}

/* ---- lists and objects -------------------------------------------------- */

typedef esp_err_t (*member_fn)(addon_js_t *j, const char *key, void *ctx);

/** An object's members, one @p member call each; a key longer than 15
 *  characters is skipped with its value. */
static esp_err_t parse_object(addon_js_t *j, const char *shape,
                              member_fn member, void *ctx)
{
    if (!addon_js_eat(j, '{'))
    {
        return addon_js_refuse(j, shape);
    }

    if (addon_js_eat(j, '}'))
    {
        return ESP_OK;
    }

    do
    {
        char key[ADDON_KEY_LEN];
        bool fit;

        if (!addon_js_string(j, key, sizeof(key), &fit) || !addon_js_eat(j, ':'))
        {
            return addon_js_malformed(j);
        }

        esp_err_t e = fit ? member(j, key, ctx)
                          : (addon_js_skip(j, ITEM_DEPTH) ? ESP_OK
                                                          : addon_js_malformed(j));

        if (e != ESP_OK)
        {
            return e;
        }
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, '}') ? ESP_OK : addon_js_malformed(j);
}

typedef esp_err_t (*item_fn)(addon_js_t *j, addon_hooks_t *h, uint8_t i);

/** A list of at most @p max items; @p item reads item number *n. */
static esp_err_t parse_list(addon_js_t *j, addon_hooks_t *h, const char *key,
                            const char *shape, uint8_t *n, uint8_t max,
                            item_fn item)
{
    if (!addon_js_eat(j, '['))
    {
        return refusef(j, "%s must be %s", key, shape);
    }

    if (addon_js_eat(j, ']'))
    {
        return ESP_OK;
    }

    do
    {
        if (*n >= max)
        {
            return refusef(j, "%s: %u at most", key, (unsigned)max);
        }

        esp_err_t e = item(j, h, *n);

        if (e != ESP_OK)
        {
            return e;
        }

        (*n)++;
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, ']') ? ESP_OK : addon_js_malformed(j);
}

/** @p name among the first @p n names, @p stride bytes apart. */
static bool seen(const char *first, size_t stride, uint8_t n, const char *name)
{
    for (uint8_t i = 0; i < n; i++)
    {
        if (strcmp(first + (size_t)i * stride, name) == 0)
        {
            return true;
        }
    }

    return false;
}

static esp_err_t name_field(addon_js_t *j, char *out, const char *sentence)
{
    esp_err_t e = addon_js_field_string(j, out, ADDON_KEY_LEN, sentence);

    return (e == ESP_OK && !addon_hook_name_ok(out))
           ? addon_js_refuse(j, sentence) : e;
}

/* ---- statuses ------------------------------------------------------------ */

static esp_err_t status_member(addon_js_t *j, const char *key, void *ctx)
{
    addon_status_decl_t *d = ctx;

    if (strcmp(key, "id") == 0)
    {
        return addon_js_field_string(j, d->id, sizeof(d->id), "a status id "
                                     "must be 1 to 15 of a-z, 0-9 and _");
    }

    if (strcmp(key, "label") == 0)
    {
        return addon_js_field_string(j, d->label, sizeof(d->label), "a "
                                     "status label must be a text of 31 "
                                     "characters at most");
    }

    return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t status_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_status_decl_t *d = &h->status[i];
    esp_err_t e = parse_object(j, "statuses must be a list of {id, label}",
                               status_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->id[0] == '\0')
    {
        return addon_js_refuse(j, "a status needs an id");
    }

    if (seen(h->status[0].id, sizeof(h->status[0]), i, d->id))
    {
        return refusef(j, "statuses: %s is given twice", d->id);
    }

    if (d->label[0] == '\0')
    {
        memcpy(d->label, d->id, sizeof(d->id)); /* the label is longer */
    }

    return ESP_OK;
}

/* ---- events -------------------------------------------------------------- */

static esp_err_t event_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    esp_err_t e = name_field(j, h->event[i], "an event name must be 1 to "
                             "15 of a-z, 0-9 and _");

    if (e == ESP_OK && seen(h->event[0], sizeof(h->event[0]), i, h->event[i]))
    {
        return refusef(j, "events: %s is given twice", h->event[i]);
    }

    return e;
}

/* ---- actions ------------------------------------------------------------- */

static esp_err_t action_member(addon_js_t *j, const char *key, void *ctx)
{
    addon_action_decl_t *d = ctx;

    if (strcmp(key, "name") == 0)
    {
        return name_field(j, d->name, "an action name must be 1 to 15 of "
                          "a-z, 0-9 and _");
    }

    if (strcmp(key, "label") == 0)
    {
        return addon_js_field_string(j, d->label, sizeof(d->label), "an "
                                     "action label must be a text of 31 "
                                     "characters at most");
    }

    return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t action_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_action_decl_t *d = &h->action[i];
    esp_err_t e = parse_object(j, "actions must be a list of {name, label}",
                               action_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->name[0] == '\0')
    {
        return addon_js_refuse(j, "an action needs a name");
    }

    if (seen(h->action[0].name, sizeof(h->action[0]), i, d->name))
    {
        return refusef(j, "actions: %s is given twice", d->name);
    }

    if (d->label[0] == '\0')
    {
        memcpy(d->label, d->name, sizeof(d->name));
    }

    return ESP_OK;
}

/* ---- values -------------------------------------------------------------- */

static esp_err_t value_member(addon_js_t *j, const char *key, void *ctx)
{
    addon_value_decl_t *d = ctx;

    if (strcmp(key, "name") == 0)
    {
        return name_field(j, d->name, "a value name must be 1 to 15 of a-z, "
                          "0-9 and _");
    }

    if (strcmp(key, "unit") == 0)
    {
        return addon_js_field_string(j, d->unit, sizeof(d->unit), "a value "
                                     "unit must be a text of 7 characters "
                                     "at most");
    }

    return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t value_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_value_decl_t *d = &h->value[i];
    esp_err_t e = parse_object(j, "values must be a list of {name, unit}",
                               value_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->name[0] == '\0')
    {
        return addon_js_refuse(j, "a value needs a name");
    }

    if (seen(h->value[0].name, sizeof(h->value[0]), i, d->name))
    {
        return refusef(j, "values: %s is given twice", d->name);
    }

    return ESP_OK;
}

/* ---- settings ------------------------------------------------------------ */

typedef struct
{
    addon_setting_decl_t *d;
    char   type[8];
    bool   type_fit;
    char   def_kind;            /* 0 none, 'n' number, 'b' bool, 's' text */
    double def_num;
    bool   def_bool;
    bool   def_fit;
    bool   bad_bound;
    double min;
    double max;
    bool   has_max_len;
    bool   bad_max_len;
    double max_len;
    char   str[ADDON_SET_STR_MAX + 1];  /* a text default, until judged */
} setting_scan_t;

static esp_err_t setting_default(addon_js_t *j, setting_scan_t *t)
{
    addon_js_ws(j);

    char c = (j->p < j->end) ? *j->p : '\0';

    if (c == '"')
    {
        t->def_kind = 's';
        return addon_js_string(j, t->str, sizeof(t->str), &t->def_fit)
               ? ESP_OK : addon_js_malformed(j);
    }

    if (c == 't' || c == 'f')
    {
        t->def_kind = 'b';
        t->def_bool = (c == 't');
        return addon_js_literal(j, (c == 't') ? "true" : "false")
               ? ESP_OK : addon_js_malformed(j);
    }

    if (c == '-' || (c >= '0' && c <= '9'))
    {
        t->def_kind = 'n';
        return addon_js_number(j, &t->def_num) ? ESP_OK
                                                : addon_js_malformed(j);
    }

    return addon_js_refuse(j, "a setting's default must be a number, true "
                           "or false, or a text");
}

static esp_err_t setting_bound(addon_js_t *j, setting_scan_t *t, bool is_min)
{
    double v = 0;

    if (!addon_js_number(j, &v))
    {
        /* not a number: judged with the type (setting_judge) */
        t->bad_bound = true;
        return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
    }

    if (is_min)
    {
        t->d->has_min = true;
        t->min = v;
    }
    else
    {
        t->d->has_max = true;
        t->max = v;
    }

    return ESP_OK;
}

static esp_err_t setting_member(addon_js_t *j, const char *key, void *ctx)
{
    setting_scan_t *t = ctx;

    if (strcmp(key, "key") == 0)
    {
        return name_field(j, t->d->key, "a setting key must be 1 to 15 of "
                          "a-z, 0-9 and _");
    }

    if (strcmp(key, "type") == 0)
    {
        return addon_js_string(j, t->type, sizeof(t->type), &t->type_fit)
               ? ESP_OK : addon_js_refuse(j, "a setting's type must be int, "
                                          "bool or string");
    }

    if (strcmp(key, "label") == 0)
    {
        return addon_js_field_string(j, t->d->label, sizeof(t->d->label),
                                     "a setting label must be a text of 31 "
                                     "characters at most");
    }

    if (strcmp(key, "default") == 0)
    {
        return setting_default(j, t);
    }

    if (strcmp(key, "min") == 0 || strcmp(key, "max") == 0)
    {
        return setting_bound(j, t, key[1] == 'i');
    }

    if (strcmp(key, "max_len") == 0)
    {
        t->has_max_len = true;

        if (!addon_js_number(j, &t->max_len))
        {
            t->bad_max_len = true;
            return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK
                                                : addon_js_malformed(j);
        }

        return ESP_OK;
    }

    return addon_js_skip(j, ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static bool whole(double v)
{
    return v == floor(v) && v >= (double)INT32_MIN && v <= (double)INT32_MAX;
}

/** A string setting: its max_len, and its default into the pool. */
static esp_err_t setting_judge_string(addon_js_t *j, addon_hooks_t *h,
                                      setting_scan_t *t)
{
    addon_setting_decl_t *d = t->d;

    d->type = ADDON_SET_STRING;
    d->max_len = ADDON_SET_STR_DEFAULT;

    if (t->has_max_len)
    {
        if (t->bad_max_len || t->max_len != floor(t->max_len) ||
            t->max_len < 1 || t->max_len > ADDON_SET_STR_MAX)
        {
            return refusef(j, "setting %s: max_len must be 1 to %d", d->key,
                           ADDON_SET_STR_MAX);
        }

        d->max_len = (uint16_t)t->max_len;
    }

    if (t->def_kind != 0 && t->def_kind != 's')
    {
        return refusef(j, "setting %s: its default must be a text", d->key);
    }

    size_t len = (t->def_kind == 's') ? strlen(t->str) : 0;

    if ((t->def_kind == 's' && !t->def_fit) || len > d->max_len)
    {
        return refusef(j, "setting %s: its default is longer than its "
                       "max_len", d->key);
    }

    d->def_off = 0;                     /* defs[0] is "" */

    if (len > 0)
    {
        size_t at = (h->defs_used == 0) ? 1 : h->defs_used;

        if (at + len + 1 > ADDON_SET_DEFS_LEN)
        {
            return refusef(j, "settings: the defaults take more than %d "
                           "characters", ADDON_SET_DEFS_LEN - 2);
        }

        memcpy(&h->defs[at], t->str, len + 1);
        d->def_off = (uint16_t)at;
        h->defs_used = (uint16_t)(at + len + 1);
    }

    return ESP_OK;
}

/** The type and the default, judged once the whole item is read. */
static esp_err_t setting_judge(addon_js_t *j, addon_hooks_t *h,
                               setting_scan_t *t)
{
    addon_setting_decl_t *d = t->d;
    bool bounds = d->has_min || d->has_max || t->bad_bound;

    if (strcmp(t->type, "real") == 0)
    {
        /* the firmware's settings have no real type (settings_field_t) */
        return refusef(j, "setting %s: real is not supported yet (int, "
                       "bool, string)", d->key);
    }

    if (strcmp(t->type, "int") == 0)
    {
        d->type = ADDON_SET_INT;

        if (t->bad_bound || (d->has_min && !whole(t->min)) ||
            (d->has_max && !whole(t->max)))
        {
            return refusef(j, "setting %s: its min and max must be whole "
                           "numbers", d->key);
        }

        d->min = d->has_min ? (int32_t)t->min : INT32_MIN;
        d->max = d->has_max ? (int32_t)t->max : INT32_MAX;

        if (d->min > d->max)
        {
            return refusef(j, "setting %s: its min is above its max", d->key);
        }

        /* settings_field_t reads min == max == 0 as "no bounds" */
        if (d->min == 0 && d->max == 0)
        {
            return refusef(j, "setting %s: its min and max are both 0",
                           d->key);
        }

        if (t->has_max_len)
        {
            return refusef(j, "setting %s: max_len is for strings", d->key);
        }

        if (t->def_kind != 0 && (t->def_kind != 'n' || !whole(t->def_num)))
        {
            return refusef(j, "setting %s: its default must be a whole "
                           "number", d->key);
        }

        int64_t def = (t->def_kind == 'n') ? (int64_t)t->def_num : 0;

        if (t->def_kind == 0)
        {
            def = (def < d->min) ? d->min : (def > d->max) ? d->max : def;
        }

        if (def < d->min || def > d->max)
        {
            return refusef(j, "setting %s: its default is outside its min "
                           "and max", d->key);
        }

        d->def_int = (int32_t)def;
        return ESP_OK;
    }

    bool is_bool = strcmp(t->type, "bool") == 0;

    if (!is_bool && strcmp(t->type, "string") != 0)
    {
        return (t->type[0] == '\0' && t->type_fit)
               ? refusef(j, "setting %s needs a type (int, bool or string)",
                         d->key)
               : refusef(j, "setting %s: its type must be int, bool or "
                         "string", d->key);
    }

    if (bounds)
    {
        return refusef(j, "setting %s: min and max are for numbers", d->key);
    }

    if (is_bool)
    {
        d->type = ADDON_SET_BOOL;

        if (t->has_max_len)
        {
            return refusef(j, "setting %s: max_len is for strings", d->key);
        }

        if (t->def_kind != 0 && t->def_kind != 'b')
        {
            return refusef(j, "setting %s: its default must be true or false",
                           d->key);
        }

        d->def_bool = t->def_bool;
        return ESP_OK;
    }

    return setting_judge_string(j, h, t);
}

static esp_err_t setting_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    setting_scan_t t;

    memset(&t, 0, sizeof(t));
    t.d = &h->setting[i];
    t.type_fit = true;

    esp_err_t e = parse_object(j, "settings must be a list of {key, type, "
                               "default, ...}", setting_member, &t);

    if (e != ESP_OK)
    {
        return e;
    }

    if (t.d->key[0] == '\0')
    {
        return addon_js_refuse(j, "a setting needs a key");
    }

    if (seen(h->setting[0].key, sizeof(h->setting[0]), i, t.d->key))
    {
        return refusef(j, "settings: %s is given twice", t.d->key);
    }

    if (t.d->label[0] == '\0')
    {
        memcpy(t.d->label, t.d->key, sizeof(t.d->key));
    }

    if (!t.type_fit)
    {
        t.type[0] = '?'; /* too long to be a type */
    }

    return setting_judge(j, h, &t);
}

/* ---- the entry points ------------------------------------------------------ */

esp_err_t addon_manifest_hook_key(addon_js_t *j, const char *key,
                                  addon_manifest_t *m, bool *handled)
{
    addon_hooks_t *h = &m->hooks;

    *handled = true;

    if (strcmp(key, "statuses") == 0)
    {
        return parse_list(j, h, key, "a list of {id, label}", &h->n_status,
                          ADDON_STATUSES_PER_ADDON, status_item);
    }

    if (strcmp(key, "events") == 0)
    {
        return parse_list(j, h, key, "a list of names", &h->n_events,
                          ADDON_EVENTS_PER_ADDON, event_item);
    }

    if (strcmp(key, "actions") == 0)
    {
        return parse_list(j, h, key, "a list of {name, label}", &h->n_actions,
                          ADDON_ACTIONS_PER_ADDON, action_item);
    }

    if (strcmp(key, "values") == 0)
    {
        return parse_list(j, h, key, "a list of {name, unit}", &h->n_values,
                          ADDON_VALUES_PER_ADDON, value_item);
    }

    if (strcmp(key, "settings") == 0)
    {
        return parse_list(j, h, key, "a list of {key, type, default, ...}",
                          &h->n_settings, ADDON_SETTINGS_PER_ADDON,
                          setting_item);
    }

    *handled = false;
    return ESP_OK;
}

esp_err_t addon_manifest_hooks_check(addon_js_t *j, const addon_manifest_t *m)
{
    for (uint8_t i = 0; i < m->hooks.n_status; i++)
    {
        if (!addon_status_id_ok(m->id, m->hooks.status[i].id))
        {
            return refusef(j, "status %s must be named %s or %s_...",
                           m->hooks.status[i].id, m->id, m->id);
        }
    }

    return ESP_OK;
}
