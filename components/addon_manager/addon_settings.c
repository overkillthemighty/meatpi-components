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
 * @file addon_settings.c
 * @brief An add-on's settings as a settings_manager descriptor
 *        `addon_<id>`, built from its manifest at init: the field table
 *        lives in PSRAM .bss for good (the manager keeps the pointer), so
 *        GET/PUT /api/settings/addon_<id>, its /schema and the settings
 *        page work as for a component.
 *
 * As for every component, a saved change is applied at the next boot:
 * on_apply (one trampoline an add-on slot) copies the values into the
 * slot, and settings() hands that copy to the add-on. settings_manager
 * has no live-apply hook (Coding Standard §4.2).
 *
 * The field table has no real type, no list of texts and no label
 * (settings_field_t), so the manifest's `real` is refused and its labels
 * are not shown.
 *
 * A string setting's text takes max_len + 1 bytes (63 unless the manifest
 * says up to 600) in one PSRAM block an add-on, allocated here at init:
 * only what the manifest asks for is paid.
 */
#include "addon_manager_private.h"
#include "addon_uninstall.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "settings_manager.h"

#include "addon_tramp.h"
#include "addon_restart.h"

#define ADDON_SETTINGS_VERSION 1

static const char *TAG = "addon_manager";

static settings_field_t s_fields[ADDON_MAX][ADDON_SETTINGS_PER_ADDON]
    EXT_RAM_BSS_ATTR;
static char s_names[ADDON_MAX][ADDON_SETTINGS_NAME_LEN] EXT_RAM_BSS_ATTR;

const char *addon_settings_name(uint8_t slot)
{
    return (slot < ADDON_MAX) ? s_names[slot] : "";
}

static void field(settings_field_t *f, const addon_hooks_t *h,
                  const addon_setting_decl_t *d)
{
    memset(f, 0, sizeof(*f));
    f->key = d->key;

    switch (d->type)
    {
        case ADDON_SET_INT:
            f->type = SETTINGS_FIELD_INT;
            f->min = d->min;
            f->max = d->max;
            f->def_int = d->def_int;
            break;
        case ADDON_SET_BOOL:
            f->type = SETTINGS_FIELD_BOOL;
            f->def_bool = d->def_bool;
            break;
        case ADDON_SET_BLE_DEVICE:
            /* 2026-12-31: a text of 24 whose "format" the page picks its
               device picker by, and the schema check judges */
            f->type = SETTINGS_FIELD_STRING;
            f->max = d->max_len;
            f->def_str = addon_setting_default_str(h, d);
            f->fmt = "ble_device";
            break;
        default:
            f->type = SETTINGS_FIELD_STRING;
            f->max = d->max_len;
            f->def_str = addon_setting_default_str(h, d);
            break;
    }
}

/* the add-on's text block: the first string setting's text */
static char *first_text(const addon_slot_t *s)
{
    for (uint8_t k = 0; k < s->man.hooks.n_settings; k++)
    {
        if (addon_set_is_text(s->man.hooks.setting[k].type))
        {
            return s->set[k].s;
        }
    }

    return NULL;
}

/* one W line a repaired item, naming the add-on and the key */
static void repair_note(void *ctx, const char *key, const char *why)
{
    ESP_LOGW(TAG, "%s: saved setting %s %s", (const char *)ctx, key, why);
}

/* 2026-12-18: what is stored for an add-on is checked against its manifest
   as it starts (settings_manager calls this before it validates): a key
   the manifest no longer declares is dropped, a value of the wrong type or
   out of range goes back to its default, and only that value (without it
   the schema would send the whole section back to its defaults, and keep
   an undeclared key). A reinstalled add-on with its settings kept gets
   the same check against its new manifest. */
int addon_settings_stored(const char *name, struct cJSON *stored)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        const addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(addon_settings_name((uint8_t)i), name) == 0)
        {
            return addon_settings_repair(&s->man.hooks, stored, repair_note,
                                         (void *)s->man.id);
        }
    }

    return 0;
}

esp_err_t addon_settings_register(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;
    uint8_t i = addon_slot_index(s);
    size_t text = addon_settings_text_size(h);
    char *block = NULL;

    if (h->n_settings == 0)
    {
        return ESP_OK;
    }

    if (text > 0)
    {
        /* kept for good, like the registration (init-time) */
        block = heap_caps_calloc(1, text, MALLOC_CAP_SPIRAM);

        if (block == NULL)
        {
            return ESP_ERR_NO_MEM;
        }
    }

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        const addon_setting_decl_t *d = &h->setting[k];

        s->set[k].s = NULL;

        if (addon_set_is_text(d->type))
        {
            s->set[k].s = block;
            block += (size_t)d->max_len + 1;
        }

        addon_setval_default(h, d, &s->set[k]);
        field(&s_fields[i][k], h, d);
    }

    snprintf(s_names[i], sizeof(s_names[i]), "addon_%s", s->man.id);

    settings_descriptor_t desc =
    {
        .name = s_names[i],
        .version = ADDON_SETTINGS_VERSION,
        .fields = s_fields[i],
        .field_count = h->n_settings,
        .on_apply = addon_tramp_apply(i),
        .on_stored = addon_settings_stored,
    };

    esp_err_t err = settings_manager_register(&desc);

    if (err != ESP_OK)
    {
        /* the add-on is refused: its block goes */
        s_names[i][0] = '\0';
        heap_caps_free((h->n_settings > 0) ? first_text(s) : NULL);
    }

    return err;
}

esp_err_t addon_settings_apply(uint8_t slot, const cJSON *settings)
{
    addon_slot_t *s = addon_slot(slot);
    const addon_hooks_t *h = &s->man.hooks;
    addon_setval_t v;

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        const addon_setting_decl_t *d = &h->setting[k];
        const cJSON *it = cJSON_GetObjectItemCaseSensitive(settings, d->key);

        /* at boot, before addon_run exists, or from addon_settings_reload()
           with the VM stopped (addon_run, the only reader: settings() runs
           there too): nothing reads the text now */
        v = s->set[k];
        addon_setval_default(h, d, &v);

        if (d->type == ADDON_SET_INT && cJSON_IsNumber(it))
        {
            double x = it->valuedouble;

            v.i = (x < d->min) ? d->min : (x > d->max) ? d->max : (int32_t)x;
        }
        else if (d->type == ADDON_SET_BOOL && cJSON_IsBool(it))
        {
            v.b = cJSON_IsTrue(it);
        }
        else if (addon_set_is_text(d->type) && v.s != NULL &&
                 cJSON_IsString(it) && it->valuestring != NULL)
        {
            snprintf(v.s, (size_t)d->max_len + 1, "%s", it->valuestring);
        }

        addon_lock();
        s->set[k] = v;
        addon_unlock();
    }

    return ESP_OK;
}

/* 2026-12-29: restart of one add-on (addon_restart.c). Its own start is its
   boot, so the saved values are read again here, never applied by
   settings_manager at runtime (Coding Standard 4.2). Only on addon_run with
   the VM stopped: the string buffers are not read concurrently. */
esp_err_t addon_settings_reload(uint8_t slot)
{
    const addon_slot_t *s = addon_slot(slot);
    const char *name = addon_settings_name(slot);
    cJSON *obj = NULL;

    if (s == NULL || name[0] == '\0')
    {
        return ESP_OK;                  /* no settings declared */
    }

    esp_err_t err = settings_manager_get(name, &obj);

    if (err == ESP_OK && obj != NULL)
    {
        err = addon_settings_apply(slot, obj);
    }
    else if (err == ESP_OK)
    {
        err = ESP_FAIL;
    }

    cJSON_Delete(obj);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "%s: its settings could not be read again: it keeps "
                 "the ones it had", s->man.id);
    }

    return err;
}
