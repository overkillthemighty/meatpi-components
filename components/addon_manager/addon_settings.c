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
 * The field table has no real type and no label (settings_field_t), so
 * the manifest's `real` is refused and its labels are not shown.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"

#include "settings_manager.h"

#include "addon_tramp.h"

#define ADDON_SETTINGS_VERSION 1

static settings_field_t s_fields[ADDON_MAX][ADDON_SETTINGS_PER_ADDON]
    EXT_RAM_BSS_ATTR;
static char s_names[ADDON_MAX][ADDON_SETTINGS_NAME_LEN] EXT_RAM_BSS_ATTR;

const char *addon_settings_name(uint8_t slot)
{
    return (slot < ADDON_MAX) ? s_names[slot] : "";
}

static void field(settings_field_t *f, const addon_setting_decl_t *d)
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
        default:
            f->type = SETTINGS_FIELD_STRING;
            f->max = ADDON_SET_STR_LEN - 1;
            f->def_str = d->def_str;
            break;
    }
}

esp_err_t addon_settings_register(addon_slot_t *s)
{
    const addon_hooks_t *h = &s->man.hooks;
    uint8_t i = addon_slot_index(s);

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        addon_setval_default(&h->setting[k], &s->set[k]);
    }

    if (h->n_settings == 0)
    {
        return ESP_OK;
    }

    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        field(&s_fields[i][k], &h->setting[k]);
    }

    snprintf(s_names[i], sizeof(s_names[i]), "addon_%s", s->man.id);

    settings_descriptor_t desc =
    {
        .name = s_names[i],
        .version = ADDON_SETTINGS_VERSION,
        .fields = s_fields[i],
        .field_count = h->n_settings,
        .on_apply = addon_tramp_apply(i),
    };

    esp_err_t err = settings_manager_register(&desc);

    if (err != ESP_OK)
    {
        s_names[i][0] = '\0';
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

        addon_setval_default(d, &v);

        if (d->type == ADDON_SET_INT && cJSON_IsNumber(it))
        {
            double x = it->valuedouble;

            v.i = (x < d->min) ? d->min : (x > d->max) ? d->max : (int32_t)x;
        }
        else if (d->type == ADDON_SET_BOOL && cJSON_IsBool(it))
        {
            v.b = cJSON_IsTrue(it);
        }
        else if (d->type == ADDON_SET_STRING && cJSON_IsString(it) &&
                 it->valuestring != NULL)
        {
            snprintf(v.s, sizeof(v.s), "%s", it->valuestring);
        }

        addon_lock();
        s->set[k] = v;
        addon_unlock();
    }

    return ESP_OK;
}
