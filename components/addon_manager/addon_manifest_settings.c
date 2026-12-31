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
 *        with its max_len; the string defaults into the slot's pool; a
 *        ble_device, 2026-12-31, with its filter),
 *        read by the manifest's scanner: nothing is allocated.
 *        Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_ble_pick.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

/* what was wrong with a filter, judged once the item's key is known */
typedef enum
{
    FB_NONE = 0,
    FB_SHAPE,                   /* not an object                          */
    FB_NAME,                    /* not 1 to 15 characters                 */
    FB_UUID,                    /* not 1 to 4 UUIDs                       */
    FB_KEY,                     /* a member other than name and uuid      */
} filter_bad_t;

typedef struct
{
    addon_setting_decl_t *d;
    char   type[12];            /* "ble_device" + NUL                     */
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
    bool   has_filter;
    uint8_t f_bad;              /* filter_bad_t                           */
    addon_pick_decl_t pick;     /* the filter, until judged               */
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

/* one UUID text of a filter into the next place */
static esp_err_t filter_uuid(addon_js_t *j, setting_scan_t *t)
{
    char text[ADDON_UUID_TEXT_MAX + 1];
    addon_uuid_t u;
    bool fit;

    if (!addon_js_string(j, text, sizeof(text), &fit))
    {
        return addon_js_malformed(j);
    }

    if (!fit || !addon_uuid_parse(text, &u) || t->pick.n_uuids >= ADDON_PICK_UUIDS_MAX)
    {
        t->f_bad = FB_UUID;
        return ESP_OK;
    }

    memcpy(t->pick.uuid[t->pick.n_uuids++], u.b, 16);
    return ESP_OK;
}

/* an item of the list: a UUID text, or anything else (skipped, a bad filter) */
static esp_err_t filter_uuid_item(addon_js_t *j, setting_scan_t *t)
{
    addon_js_ws(j);

    if (j->p < j->end && *j->p == '"')
    {
        return filter_uuid(j, t);
    }

    t->f_bad = FB_UUID;
    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH + 2) ? ESP_OK : addon_js_malformed(j);
}

/* "uuid": a text, or a list of 1 to 4 */
static esp_err_t filter_uuids(addon_js_t *j, setting_scan_t *t)
{
    addon_js_ws(j);
    t->pick.n_uuids = 0;

    if (j->p < j->end && *j->p == '"')
    {
        return filter_uuid(j, t);
    }

    if (!addon_js_eat(j, '['))
    {
        t->f_bad = FB_UUID;
        return addon_js_skip(j, ADDON_JS_ITEM_DEPTH + 1) ? ESP_OK : addon_js_malformed(j);
    }

    if (!addon_js_eat(j, ']'))
    {
        do
        {
            esp_err_t e = filter_uuid_item(j, t);

            if (e != ESP_OK)
            {
                return e;
            }
        } while (addon_js_eat(j, ','));

        if (!addon_js_eat(j, ']'))
        {
            return addon_js_malformed(j);
        }
    }

    if (t->pick.n_uuids == 0)
    {
        t->f_bad = FB_UUID;             /* an empty list */
    }

    return ESP_OK;
}

static esp_err_t filter_member(addon_js_t *j, const char *key, void *ctx)
{
    setting_scan_t *t = ctx;

    if (strcmp(key, "name") == 0)
    {
        bool fit;

        addon_js_ws(j);

        if (j->p >= j->end || *j->p != '"')
        {
            t->f_bad = FB_NAME;
            return addon_js_skip(j, ADDON_JS_ITEM_DEPTH + 1) ? ESP_OK : addon_js_malformed(j);
        }

        if (!addon_js_string(j, t->pick.prefix, sizeof(t->pick.prefix), &fit))
        {
            return addon_js_malformed(j);
        }

        t->pick.prefix_len = (uint8_t)strlen(t->pick.prefix);

        if (!fit || t->pick.prefix_len == 0)
        {
            t->f_bad = FB_NAME;
        }

        return ESP_OK;
    }

    if (strcmp(key, "uuid") == 0)
    {
        return filter_uuids(j, t);
    }

    t->f_bad = FB_KEY;                  /* refused, not skipped: a typo fails closed */
    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH + 1) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t setting_filter(addon_js_t *j, setting_scan_t *t)
{
    addon_js_ws(j);
    t->has_filter = true;
    t->f_bad = FB_NONE;
    memset(&t->pick, 0, sizeof(t->pick));

    if (j->p >= j->end || *j->p != '{')
    {
        t->f_bad = FB_SHAPE;
        return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
    }

    return addon_js_object(j, "", filter_member, t);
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
                                          "bool, string or ble_device");
    }

    if (strcmp(key, "filter") == 0)
    {
        return setting_filter(j, t);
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

/** @p str (len > 0) into the slot's pool of defaults; d->def_off points at it. */
static esp_err_t setting_store_default(addon_js_t *j, addon_hooks_t *h,
                                       addon_setting_decl_t *d, const char *str)
{
    size_t len = strlen(str);

    d->def_off = 0;                     /* defs[0] is "" */

    if (len > 0)
    {
        size_t at = (h->defs_used == 0) ? 1 : h->defs_used;

        if (at + len + 1 > ADDON_SET_DEFS_LEN)
        {
            return addon_js_refusef(j, "settings: the defaults take more than %d "
                                    "characters", ADDON_SET_DEFS_LEN - 2);
        }

        memcpy(&h->defs[at], str, len + 1);
        d->def_off = (uint16_t)at;
        h->defs_used = (uint16_t)(at + len + 1);
    }

    return ESP_OK;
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

    return setting_store_default(j, h, d, (t->def_kind == 's') ? t->str : "");
}

/** A ble_device setting (2026-12-31): a text of 24 at most, "" or an address; its
 *  filter into the add-on's list of them. */
static esp_err_t setting_judge_device(addon_js_t *j, addon_hooks_t *h,
                                      setting_scan_t *t)
{
    addon_setting_decl_t *d = t->d;

    d->type = ADDON_SET_BLE_DEVICE;
    d->max_len = ADDON_SET_DEV_LEN;

    if (t->has_max_len)
    {
        return addon_js_refusef(j, "setting %s: a ble_device setting takes no "
                                "max_len", d->key);
    }

    if (t->def_kind != 0 && t->def_kind != 's')
    {
        return addon_js_refusef(j, "setting %s: its default must be a text", d->key);
    }

    if (t->def_kind == 's' && (!t->def_fit || !addon_pick_value_ok(t->str)))
    {
        /* the whole sentence must fit the slot's detail (95 characters) */
        return addon_js_refusef(j, "setting %s: its default must be an address "
                                "like aa:bb:cc:dd:ee:ff, or empty", d->key);
    }

    if (t->f_bad == FB_SHAPE)
    {
        return addon_js_refusef(j, "setting %s: its filter must be an object with "
                                "name and uuid", d->key);
    }

    if (t->f_bad == FB_NAME)
    {
        return addon_js_refusef(j, "setting %s: its filter name must be 1 to 15 "
                                "characters", d->key);
    }

    if (t->f_bad == FB_UUID)
    {
        return addon_js_refusef(j, "setting %s: its filter uuid must be a UUID or a "
                                "list of 1 to 4 UUIDs", d->key);
    }

    if (t->f_bad == FB_KEY)
    {
        return addon_js_refusef(j, "setting %s: its filter takes only name and uuid",
                                d->key);
    }

    if (h->n_pick >= ADDON_PICK_PER_ADDON)
    {
        return addon_js_refuse(j, "settings: at most 4 of type ble_device");
    }

    esp_err_t e = setting_store_default(j, h, d, (t->def_kind == 's') ? t->str : "");

    if (e == ESP_OK)
    {
        t->pick.setting = (uint8_t)(d - h->setting);
        h->pick[h->n_pick++] = t->pick;
    }

    return e;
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

    bool is_dev = strcmp(t->type, "ble_device") == 0;

    if (t->has_filter && !is_dev && (strcmp(t->type, "int") == 0 ||
                                     strcmp(t->type, "bool") == 0 ||
                                     strcmp(t->type, "string") == 0))
    {
        return addon_js_refusef(j, "setting %s: only a ble_device setting takes a "
                                "filter", d->key);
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

    if (!is_bool && !is_dev && strcmp(t->type, "string") != 0)
    {
        return (t->type[0] == '\0' && t->type_fit)
               ? addon_js_refusef(j, "setting %s needs a type (int, bool, string or "
                                  "ble_device)", d->key)
               : addon_js_refusef(j, "setting %s: its type must be int, bool, string "
                                  "or ble_device", d->key);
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

    return is_dev ? setting_judge_device(j, h, t) : setting_judge_string(j, h, t);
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
