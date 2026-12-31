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

#include <stdarg.h>
#include <stdio.h>
#include <string.h>


esp_err_t addon_js_refusef(addon_js_t *j, const char *fmt, ...)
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

/** An object's members, one @p member call each; a key longer than 15
 *  characters is skipped with its value. */
esp_err_t addon_js_object(addon_js_t *j, const char *shape,
                          addon_js_member_fn member, void *ctx)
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
                          : (addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK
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
        return addon_js_refusef(j, "%s must be %s", key, shape);
    }

    if (addon_js_eat(j, ']'))
    {
        return ESP_OK;
    }

    do
    {
        if (*n >= max)
        {
            return addon_js_refusef(j, "%s: %u at most", key, (unsigned)max);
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
bool addon_hook_seen(const char *first, size_t stride, uint8_t n,
                     const char *name)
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

esp_err_t addon_hook_name_field(addon_js_t *j, char *out,
                                const char *sentence)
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

    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t status_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_status_decl_t *d = &h->status[i];
    esp_err_t e = addon_js_object(j, "statuses must be a list of {id, label}",
                               status_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->id[0] == '\0')
    {
        return addon_js_refuse(j, "a status needs an id");
    }

    if (addon_hook_seen(h->status[0].id, sizeof(h->status[0]), i, d->id))
    {
        return addon_js_refusef(j, "statuses: %s is given twice", d->id);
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
    esp_err_t e = addon_hook_name_field(j, h->event[i], "an event name must be 1 to "
                             "15 of a-z, 0-9 and _");

    if (e == ESP_OK && addon_hook_seen(h->event[0], sizeof(h->event[0]), i, h->event[i]))
    {
        return addon_js_refusef(j, "events: %s is given twice", h->event[i]);
    }

    return e;
}

/* ---- actions ------------------------------------------------------------- */

static esp_err_t action_member(addon_js_t *j, const char *key, void *ctx)
{
    addon_action_decl_t *d = ctx;

    if (strcmp(key, "name") == 0)
    {
        return addon_hook_name_field(j, d->name, "an action name must be 1 to 15 of "
                                     "a-z, 0-9 and _");
    }

    if (strcmp(key, "label") == 0)
    {
        return addon_js_field_string(j, d->label, sizeof(d->label), "an "
                                     "action label must be a text of 31 "
                                     "characters at most");
    }

    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t action_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_action_decl_t *d = &h->action[i];
    esp_err_t e = addon_js_object(j, "actions must be a list of {name, label}",
                               action_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->name[0] == '\0')
    {
        return addon_js_refuse(j, "an action needs a name");
    }

    if (addon_hook_seen(h->action[0].name, sizeof(h->action[0]), i, d->name))
    {
        return addon_js_refusef(j, "actions: %s is given twice", d->name);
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
        return addon_hook_name_field(j, d->name, "a value name must be 1 to 15 of a-z, "
                                     "0-9 and _");
    }

    if (strcmp(key, "unit") == 0)
    {
        return addon_js_field_string(j, d->unit, sizeof(d->unit), "a value "
                                     "unit must be a text of 7 characters "
                                     "at most");
    }

    return addon_js_skip(j, ADDON_JS_ITEM_DEPTH) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t value_item(addon_js_t *j, addon_hooks_t *h, uint8_t i)
{
    addon_value_decl_t *d = &h->value[i];
    esp_err_t e = addon_js_object(j, "values must be a list of {name, unit}",
                               value_member, d);

    if (e != ESP_OK)
    {
        return e;
    }

    if (d->name[0] == '\0')
    {
        return addon_js_refuse(j, "a value needs a name");
    }

    if (addon_hook_seen(h->value[0].name, sizeof(h->value[0]), i, d->name))
    {
        return addon_js_refusef(j, "values: %s is given twice", d->name);
    }

    return ESP_OK;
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
        esp_err_t e = parse_list(j, h, key, "a list of {key, type, "
                                 "default, ...}", &h->n_settings,
                                 ADDON_SETTINGS_PER_ADDON,
                                 addon_manifest_setting_item);
        size_t worst = addon_settings_json_worst(h);

        if (e == ESP_OK && worst > ADDON_SET_JSON_MAX)
        {
            /* a save sends them all at once: past the body limit of a
               PUT, the page could never save them */
            e = addon_js_refusef(j, "settings: a save can take %u bytes, "
                                 "more than %u", (unsigned)worst,
                                 (unsigned)ADDON_SET_JSON_MAX);
        }

        return e;
    }

    *handled = false;
    return ESP_OK;
}

esp_err_t addon_manifest_hooks_check(addon_js_t *j, const addon_manifest_t *m)
{
    /* 2026-12-31: connecting to the devices picked in the settings needs a
       setting to pick them in */
    if ((m->perms.bits & ADDON_PERM_BLE_PICKED) != 0 && m->hooks.n_pick == 0)
    {
        return addon_js_refuse(j, "the permission ble.connect:picked needs a setting "
                               "of type ble_device");
    }

    for (uint8_t i = 0; i < m->hooks.n_status; i++)
    {
        if (!addon_status_id_ok(m->id, m->hooks.status[i].id))
        {
            return addon_js_refusef(j, "status %s must be named %s or %s_...",
                                    m->hooks.status[i].id, m->id, m->id);
        }
    }

    return ESP_OK;
}
