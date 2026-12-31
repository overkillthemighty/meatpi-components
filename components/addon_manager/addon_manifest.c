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
 * @file addon_manifest.c
 * @brief PURE: manifest.json read into addon_manifest_t, with a small
 *        JSON scanner that allocates nothing (no cJSON on the add-on
 *        path: its small nodes would land in internal RAM). Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_ble.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static esp_err_t parse_resources(addon_js_t *j, addon_manifest_t *m)
{
    if (!addon_js_eat(j, '{'))
    {
        return addon_js_refuse(j, "resources must be an object");
    }

    if (addon_js_eat(j, '}'))
    {
        return ESP_OK;
    }

    do
    {
        char key[16];
        bool fit;
        double d;

        if (!addon_js_string(j, key, sizeof(key), &fit) || !addon_js_eat(j, ':'))
        {
            return addon_js_malformed(j);
        }

        if (fit && strcmp(key, "psram_kb") == 0)
        {
            if (!addon_js_number(j, &d) || d < ADDON_PSRAM_KB_MIN ||
                d > ADDON_PSRAM_KB_MAX || d != (double)(uint32_t)d)
            {
                return addon_js_refuse(j, "psram_kb must be a whole number from 16 "
                                       "to 1024");
            }

            m->psram_kb = (uint32_t)d;
        }
        else if (fit && strcmp(key, "sd_kb") == 0)
        {
            /* the `sd` permission's quota (2026-12-18) */
            if (!addon_js_number(j, &d) || d < ADDON_SD_KB_MIN ||
                d > ADDON_SD_KB_MAX || d != (double)(uint32_t)d)
            {
                return addon_js_refuse(j, "sd_kb must be a whole number from 1 "
                                       "to 65536");
            }

            m->sd_kb = (uint32_t)d;
        }
        else if (fit && strcmp(key, "internal_kb") == 0)
        {
            if (!addon_js_number(j, &d) || d != 0.0)
            {
                return addon_js_refuse(j, "internal_kb must be 0: an add-on gets no "
                                       "internal RAM");
            }
        }
        else if (fit && strcmp(key, "cpu") == 0)
        {
            char cls[8];

            if (!addon_js_string(j, cls, sizeof(cls), &fit) || !fit ||
                (strcmp(cls, "low") != 0 && strcmp(cls, "normal") != 0))
            {
                return addon_js_refuse(j, "cpu must be \"low\" or \"normal\"");
            }

            m->cpu = (cls[0] == 'n') ? ADDON_CPU_NORMAL : ADDON_CPU_LOW;
        }
        else if (!addon_js_skip(j, 2))
        {
            return addon_js_malformed(j);
        }
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, '}') ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t parse_permissions(addon_js_t *j, addon_manifest_t *m)
{
    if (!addon_js_eat(j, '['))
    {
        return addon_js_refuse(j, "permissions must be a list of names");
    }

    if (addon_js_eat(j, ']'))
    {
        return ESP_OK;
    }

    do
    {
        char perm[32];
        bool fit;

        if (!addon_js_string(j, perm, sizeof(perm), &fit) || perm[0] == 0)
        {
            return addon_js_refuse(j, "permissions must be a list of names");
        }

        if (m->n_permissions == UINT8_MAX)
        {
            return addon_js_refuse(j, "permissions has too many names");
        }

        /* default deny: a name the engine does not know refuses the
           manifest, so a typo fails closed and never silently open */
        addon_perm_result_t r = fit ? addon_perm_add(&m->perms, perm)
                                    : ADDON_PERM_UNKNOWN;

        if (r == ADDON_PERM_TOO_MANY)
        {
            return addon_js_refuse(j, "permissions: 4 serial:VID:PID names at "
                                   "most");
        }

        if (r != ADDON_PERM_OK)
        {
            return fit ? addon_js_refusef(j, "permission \"%s\" is not known",
                                          perm)
                       : addon_js_refuse(j, "permissions: a name is not known");
        }

        m->n_permissions++;
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, ']') ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t parse_key(addon_js_t *j, const char *key, addon_manifest_t *m)
{
    if (strcmp(key, "id") == 0)
    {
        return addon_js_field_string(j, m->id, sizeof(m->id),
                                     "the id must be 1 to 15 of a-z, 0-9 and _");
    }

    if (strcmp(key, "version") == 0)
    {
        return addon_js_field_string(j, m->version, sizeof(m->version),
                                     "the version must be a text of 1 to 15 "
                                     "characters");
    }

    if (strcmp(key, "name") == 0)
    {
        return addon_js_field_string(j, m->name, sizeof(m->name),
                                     "the name must be a text of 31 characters at "
                                     "most");
    }

    if (strcmp(key, "main") == 0)
    {
        return addon_js_field_string(j, m->main, sizeof(m->main),
                                     "main must be a file name ending in .be");
    }

    if (strcmp(key, "firmware") == 0)
    {
        return addon_js_field_string(j, m->firmware, sizeof(m->firmware),
                                     "firmware must be a text of 23 characters at "
                                     "most");
    }

    if (strcmp(key, "resources") == 0)
    {
        return parse_resources(j, m);
    }

    if (strcmp(key, "permissions") == 0)
    {
        return parse_permissions(j, m);
    }

    if (strcmp(key, "ble") == 0)
    {
        return addon_manifest_ble_parse(j, m);      /* 2026-12-28 */
    }

    bool handled = false;
    esp_err_t e = addon_manifest_hook_key(j, key, m, &handled);

    if (handled)
    {
        return e;
    }

    return addon_js_skip(j, 1) ? ESP_OK : addon_js_malformed(j);
}

static esp_err_t check(addon_js_t *j, addon_manifest_t *m)
{
    if (m->id[0] == '\0')
    {
        return addon_js_refuse(j, "the id is missing");
    }

    if (!addon_id_ok(m->id))
    {
        return addon_js_refuse(j, "the id must be 1 to 15 of a-z, 0-9 and _");
    }

    if (m->version[0] == '\0')
    {
        return addon_js_refuse(j, "the version is missing");
    }

    if (!addon_file_name_ok(m->main))
    {
        return addon_js_refuse(j, "main must be a file name ending in .be");
    }

    esp_err_t e = addon_manifest_ble_check(j, m);

    return (e != ESP_OK) ? e : addon_manifest_hooks_check(j, m);
}

esp_err_t addon_manifest_parse(const char *json, size_t len,
                               addon_manifest_t *out, char *err,
                               size_t err_len)
{
    addon_js_t j = { json, json + len, err, err_len, false };

    if (err != NULL && err_len > 0)
    {
        err[0] = '\0';
    }

    if (json == NULL || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));
    snprintf(out->main, sizeof(out->main), "main.be");
    out->psram_kb = ADDON_PSRAM_KB_DEFAULT;
    out->sd_kb = ADDON_SD_KB_DEFAULT;
    out->cpu = ADDON_CPU_LOW;

    if (len > ADDON_MANIFEST_MAX)
    {
        (void)addon_js_refuse(&j, "manifest.json is larger than 4 KB");
        return ESP_ERR_INVALID_SIZE;
    }

    if (!addon_js_eat(&j, '{'))
    {
        return addon_js_refuse(&j, "manifest.json is not a JSON object");
    }

    if (!addon_js_eat(&j, '}'))
    {
        do
        {
            char key[16];
            bool fit;

            if (!addon_js_string(&j, key, sizeof(key), &fit) || !addon_js_eat(&j, ':'))
            {
                return addon_js_malformed(&j);
            }

            esp_err_t e = fit ? parse_key(&j, key, out)
                              : (addon_js_skip(&j, 1) ? ESP_OK : addon_js_malformed(&j));

            if (e != ESP_OK)
            {
                return e;
            }
        } while (addon_js_eat(&j, ','));

        if (!addon_js_eat(&j, '}'))
        {
            return addon_js_malformed(&j);
        }
    }

    addon_js_ws(&j);

    if (j.p != j.end)
    {
        return addon_js_refuse(&j, "manifest.json has text after its object");
    }

    return check(&j, out);
}

bool addon_id_ok(const char *id)
{
    size_t n = 0;

    for (; id != NULL && id[n] != '\0'; n++)
    {
        char c = id[n];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            return false;
        }
    }

    return n >= 1 && n < ADDON_ID_LEN;
}

bool addon_file_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n < 4 || n >= ADDON_MAIN_LEN || strcmp(name + n - 3, ".be") != 0 ||
        strstr(name, "..") != NULL || name[0] == '.')
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        /* lower case only (2026-12-30): a package can carry no other name
           (addon_wca_core.c be_name_ok), so main must not ask for one */
        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '-' || c == '.'))
        {
            return false;
        }
    }

    return true;
}
