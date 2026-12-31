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
 * @file addon_settings_check.c
 * @brief PURE (2026-12-18): the rules of "settings on install and
 *        uninstall" that need no device. The route and the query of
 *        DELETE /api/addons/<id>[/settings], the saved settings that no
 *        add-on's folder explains (the leftovers), and the check of a
 *        stored section against the manifest at load. Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_ble_pick.h"
#include "addon_uninstall.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

#define SECTION_PREFIX "addon_"

addon_route_t addon_route_parse(const char *uri, char *id, size_t cap,
                                const char **query)
{
    static const char BASE[] = "/api/addons/";
    size_t base = sizeof(BASE) - 1;

    *query = "";
    id[0] = '\0';

    if (uri == NULL || strncmp(uri, BASE, base) != 0)
    {
        return ADDON_ROUTE_BAD;
    }

    const char *p = uri + base;
    size_t n = 0;

    /* 2026-12-29: exactly /api/addons/install, no id (POST, the .wca) */
    if (strncmp(p, "install", 7) == 0 && (p[7] == '\0' || p[7] == '?'))
    {
        *query = (p[7] == '?') ? p + 8 : "";
        return ADDON_ROUTE_INSTALL;
    }

    while (p[n] != '\0' && p[n] != '/' && p[n] != '?')
    {
        n++;
    }

    if (n == 0 || n >= cap)
    {
        return ADDON_ROUTE_BAD;
    }

    memcpy(id, p, n);
    id[n] = '\0';

    const char *rest = p + n;
    addon_route_t r = ADDON_ROUTE_UNINSTALL;

    static const struct
    {
        const char    *tail;
        addon_route_t  route;
    } TAILS[] =
    {
        { "/settings", ADDON_ROUTE_SETTINGS },
        { "/disable", ADDON_ROUTE_DISABLE },    /* 2026-12-24 */
        { "/enable", ADDON_ROUTE_ENABLE },
        { "/ui", ADDON_ROUTE_UI },              /* 2026-12-28 */
        { "/restart", ADDON_ROUTE_RESTART },    /* 2026-12-29 */
        { "/find", ADDON_ROUTE_FIND },          /* 2026-12-31 */
    };

    for (size_t i = 0; i < sizeof(TAILS) / sizeof(TAILS[0]); i++)
    {
        size_t tl = strlen(TAILS[i].tail);

        if (strncmp(rest, TAILS[i].tail, tl) == 0 &&
            (rest[tl] == '\0' || rest[tl] == '?'))
        {
            r = TAILS[i].route;
            rest += tl;
            break;
        }
    }

    if (*rest == '?')
    {
        *query = rest + 1;
    }
    else if (*rest != '\0')
    {
        return ADDON_ROUTE_BAD;     /* a longer path is no route of ours */
    }

    return r;
}

int addon_ui_verdict(bool folder, bool file, size_t size, size_t max,
                     const char **sentence)
{
    *sentence = "";

    if (!folder)
    {
        *sentence = ADDON_ERR_NO_ADDON;
        return 404;
    }

    if (!file)
    {
        *sentence = ADDON_ERR_UI_NONE;
        return 404;
    }

    if (size > max)
    {
        *sentence = ADDON_ERR_UI_BIG;
        return 413;
    }

    return 0;
}

const char *addon_uninstall_query(const char *query, addon_settings_mode_t *mode)
{
    const char *p = (query != NULL) ? query : "";

    *mode = ADDON_SETTINGS_NONE;

    while (*p != '\0')
    {
        size_t len = strcspn(p, "&");

        if (len > 9 && strncmp(p, "settings=", 9) == 0)
        {
            const char *v = p + 9;
            size_t vl = len - 9;

            if (vl == 4 && strncmp(v, "keep", 4) == 0)
            {
                *mode = ADDON_SETTINGS_KEEP;
            }
            else if (vl == 6 && strncmp(v, "delete", 6) == 0)
            {
                *mode = ADDON_SETTINGS_DELETE;
            }

            break;                  /* the first one counts */
        }

        p += len + ((p[len] == '&') ? 1 : 0);
    }

    return (*mode == ADDON_SETTINGS_NONE) ? ADDON_ERR_SETTINGS : NULL;
}

/* the id of a section named addon_<id>, or NULL when it is not one */
static const char *section_id(const char *name)
{
    size_t pl = sizeof(SECTION_PREFIX) - 1;

    if (strncmp(name, SECTION_PREFIX, pl) != 0 || !addon_id_ok(name + pl))
    {
        return NULL;
    }

    return name + pl;
}

size_t addon_leftover_pick(const char *const *sections, size_t n_sections,
                           const char *const *folders, size_t n_folders,
                           size_t *out, size_t max)
{
    size_t n = 0;

    for (size_t i = 0; i < n_sections && n < max; i++)
    {
        const char *id = section_id(sections[i]);
        bool home = false;

        for (size_t k = 0; id != NULL && k < n_folders && !home; k++)
        {
            home = (strcmp(folders[k], id) == 0);
        }

        if (id != NULL && !home)
        {
            out[n++] = i;
        }
    }

    return n;
}

/* ---- a stored section against the manifest ----------------------------- */

static const addon_setting_decl_t *declared(const addon_hooks_t *h,
                                            const char *key)
{
    for (uint8_t k = 0; k < h->n_settings; k++)
    {
        if (strcmp(h->setting[k].key, key) == 0)
        {
            return &h->setting[k];
        }
    }

    return NULL;
}

/* why @p it does not fit @p d (into @p why), or false when it does */
static bool misfit(const addon_hooks_t *h, const addon_setting_decl_t *d,
                   const cJSON *it, char *why, size_t cap, cJSON **fix)
{
    *fix = NULL;

    if (d->type == ADDON_SET_INT)
    {
        double v = cJSON_IsNumber(it) ? it->valuedouble : 0;

        if (cJSON_IsNumber(it) && v == floor(v) && v >= d->min && v <= d->max)
        {
            return false;
        }

        snprintf(why, cap, "is not a whole number from %ld to %ld: the "
                 "default %ld is used", (long)d->min, (long)d->max,
                 (long)d->def_int);
        *fix = cJSON_CreateNumber(d->def_int);
    }
    else if (d->type == ADDON_SET_BOOL)
    {
        if (cJSON_IsBool(it))
        {
            return false;
        }

        snprintf(why, cap, "is not true or false: the default %s is used",
                 d->def_bool ? "true" : "false");
        *fix = cJSON_CreateBool(d->def_bool);
    }
    else
    {
        if (cJSON_IsString(it) && it->valuestring != NULL &&
            strlen(it->valuestring) <= d->max_len &&
            (d->type != ADDON_SET_BLE_DEVICE ||
             addon_pick_value_ok(it->valuestring)))
        {
            return false;
        }

        if (d->type == ADDON_SET_BLE_DEVICE)
        {
            snprintf(why, cap, "is not empty or a Bluetooth address like "
                     "aa:bb:cc:dd:ee:ff: the default is used");
        }
        else
        {
            snprintf(why, cap, "is not a text of %u bytes at most: the default "
                     "is used", (unsigned)d->max_len);
        }

        *fix = cJSON_CreateString(addon_setting_default_str(h, d));
    }

    return true;
}

int addon_settings_repair(const addon_hooks_t *h, cJSON *stored,
                          addon_repair_note_t note, void *ctx)
{
    int n = 0;
    char why[96];

    if (!cJSON_IsObject(stored))
    {
        return 0;                   /* the schema sends that to the defaults */
    }

    for (cJSON *it = stored->child, *next; it != NULL; it = next)
    {
        const addon_setting_decl_t *d;
        cJSON *fix;

        next = it->next;
        d = (it->string != NULL) ? declared(h, it->string) : NULL;

        if (d == NULL)
        {
            note(ctx, (it->string != NULL) ? it->string : "?",
                 "is not in the manifest: dropped");
            cJSON_Delete(cJSON_DetachItemViaPointer(stored, it));
            n++;
        }
        else if (misfit(h, d, it, why, sizeof(why), &fix))
        {
            note(ctx, d->key, why);

            if (fix != NULL)
            {
                /* not ReplaceItemViaPointer: it leaves the new item unnamed */
                cJSON_ReplaceItemInObjectCaseSensitive(stored, d->key, fix);
            }

            n++;
        }
    }

    return n;
}
