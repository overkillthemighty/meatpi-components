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
 * @file addon_manifest_settings.c
 * @brief PURE: one item of the manifest's `settings` (int, bool, string
 *        with its max_len; the string defaults into the slot's pool),
 *        read by the manifest's scanner: nothing is allocated.
 *        Host-tested.
 */
#include "addon_manager_private.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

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
        return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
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
        return addon_hook_name_field(j, t->d->key, "a setting key must be 1 to 15 of "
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
            return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK
                                                : addon_js_malformed(j);
        }

        return ESP_OK;
    }

    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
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
            return addon_js_refusef(j, "setting %s: max_len must be 1 to %d", d->key,
                                    ADDON_SET_STR_MAX);
        }

        d->max_len = (uint16_t)t->max_len;
    }

    if (t->def_kind != 0 && t->def_kind != 's')
    {
        return addon_js_refusef(j, "setting %s: its default must be a text", d->key);
    }

    size_t len = (t->def_kind == 's') ? strlen(t->str) : 0;

    if ((t->def_kind == 's' && !t->def_fit) || len > d->max_len)
    {
        return addon_js_refusef(j, "setting %s: its default is longer than its "
                                "max_len", d->key);
    }

    d->def_off = 0;                     /* defs[0] is "" */

    if (len > 0)
    {
        size_t at = (h->defs_used == 0) ? 1 : h->defs_used;

        if (at + len + 1 > ADDON_SET_DEFS_LEN)
        {
            return addon_js_refusef(j, "settings: the defaults take more than %d "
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
        return addon_js_refusef(j, "setting %s: real is not supported yet (int, "
                                "bool, string)", d->key);
    }

    if (strcmp(t->type, "int") == 0)
    {
        d->type = ADDON_SET_INT;

        if (t->bad_bound || (d->has_min && !whole(t->min)) ||
            (d->has_max && !whole(t->max)))
        {
            return addon_js_refusef(j, "setting %s: its min and max must be whole "
                                    "numbers", d->key);
        }

        d->min = d->has_min ? (int32_t)t->min : INT32_MIN;
        d->max = d->has_max ? (int32_t)t->max : INT32_MAX;

        if (d->min > d->max)
        {
            return addon_js_refusef(j, "setting %s: its min is above its max", d->key);
        }

        /* settings_field_t reads min == max == 0 as "no bounds" */
        if (d->min == 0 && d->max == 0)
        {
            return addon_js_refusef(j, "setting %s: its min and max are both 0",
                                    d->key);
        }

        if (t->has_max_len)
        {
            return addon_js_refusef(j, "setting %s: max_len is for strings", d->key);
        }

        if (t->def_kind != 0 && (t->def_kind != 'n' || !whole(t->def_num)))
        {
            return addon_js_refusef(j, "setting %s: its default must be a whole "
                                    "number", d->key);
        }

        int64_t def = (t->def_kind == 'n') ? (int64_t)t->def_num : 0;

        if (t->def_kind == 0)
        {
            def = (def < d->min) ? d->min : (def > d->max) ? d->max : def;
        }

        if (def < d->min || def > d->max)
        {
            return addon_js_refusef(j, "setting %s: its default is outside its min "
                                    "and max", d->key);
        }

        d->def_int = (int32_t)def;
        return ESP_OK;
    }

    bool is_bool = strcmp(t->type, "bool") == 0;

    if (!is_bool && strcmp(t->type, "string") != 0)
    {
        return (t->type[0] == '\0' && t->type_fit)
               ? addon_js_refusef(j, "setting %s needs a type (int, bool or string)",
                                  d->key)
               : addon_js_refusef(j, "setting %s: its type must be int, bool or "
                                  "string", d->key);
    }

    if (bounds)
    {
        return addon_js_refusef(j, "setting %s: min and max are for numbers", d->key);
    }

    if (is_bool)
    {
        d->type = ADDON_SET_BOOL;

        if (t->has_max_len)
        {
            return addon_js_refusef(j, "setting %s: max_len is for strings", d->key);
        }

        if (t->def_kind != 0 && t->def_kind != 'b')
        {
            return addon_js_refusef(j, "setting %s: its default must be true or false",
                                    d->key);
        }

        d->def_bool = t->def_bool;
        return ESP_OK;
    }

    return setting_judge_string(j, h, t);
}

esp_err_t addon_manifest_setting_item(addon_js_t *j, addon_hooks_t *h,
                                      uint8_t i)
{
    setting_scan_t t;

    memset(&t, 0, sizeof(t));
    t.d = &h->setting[i];
    t.type_fit = true;

    esp_err_t e = addon_js_object(j, "settings must be a list of {key, type, "
                               "default, ...}", setting_member, &t);

    if (e != ESP_OK)
    {
        return e;
    }

    if (t.d->key[0] == '\0')
    {
        return addon_js_refuse(j, "a setting needs a key");
    }

    if (addon_hook_seen(h->setting[0].key, sizeof(h->setting[0]), i, t.d->key))
    {
        return addon_js_refusef(j, "settings: %s is given twice", t.d->key);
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
