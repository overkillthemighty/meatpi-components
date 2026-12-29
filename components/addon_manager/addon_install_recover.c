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
 * @file addon_install_recover.c
 * @brief Boot recovery of the .wca install (2026-12-29): an interrupted
 *        swap is finished or undone before the folder scan.
 *
 *        An upgrade renames /data/addons/<id> to .old_<id> and .inst to
 *        <id>. For every .old_<id> (the suffix a valid id) left behind:
 *        when .old_<id>/manifest.json exists and <id> is missing, or is
 *        there without a manifest.json (2026-12-29: a kv.json or a disabled
 *        flag written into the folder a failed put-back left empty), the
 *        swap was cut between its two renames and the old folder is
 *        renamed back (addon_recover_action, pure, tested); otherwise it
 *        is the leftover of a finished swap (or of an uninstall) and is
 *        removed, its manifest.json first, so that a removal cut short
 *        can never be taken for a folder to restore.
 *        .inst is always removed.
 */
#include "addon_manager_private.h"
#include "addon_uninstall.h"
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"

#include "filesystem.h"

#define OLD_MAX   ADDON_MAX     /* .old_<id> folders looked at             */
#define NAME_LEN  (sizeof(ADDON_OLD_PREFIX) + ADDON_ID_LEN)
#define DIR_LEN   (sizeof(ADDON_ROOT) + NAME_LEN + 2)
#define PATH_LEN  (DIR_LEN + sizeof(ADDON_WCA_MANIFEST) + 2)

static const char *TAG = "addon_manager";

typedef struct
{
    char   name[OLD_MAX][NAME_LEN];
    size_t n;
} olds_t;

bool addon_install_discard(const char *folder)
{
    char mfile[PATH_LEN];

    snprintf(mfile, sizeof(mfile), "%s/" ADDON_WCA_MANIFEST, folder);
    (void)filesystem_delete(mfile);
    (void)filesystem_delete_tree(folder, NULL);
    return !filesystem_exists(folder);
}

static esp_err_t on_old(const char *name, bool is_dir, size_t size, void *ctx)
{
    olds_t *o = ctx;
    size_t pre = sizeof(ADDON_OLD_PREFIX) - 1;

    (void)size;

    if (is_dir && strncmp(name, ADDON_OLD_PREFIX, pre) == 0 &&
        strlen(name) < NAME_LEN && addon_id_ok(name + pre) && o->n < OLD_MAX)
    {
        memcpy(o->name[o->n++], name, strlen(name) + 1);
    }

    return ESP_OK;
}

static void recover_one(const char *name)
{
    char old[DIR_LEN];
    char dir[DIR_LEN];
    char mfile[PATH_LEN];
    const char *id = name + sizeof(ADDON_OLD_PREFIX) - 1;

    snprintf(old, sizeof(old), ADDON_ROOT "/%s", name);
    snprintf(dir, sizeof(dir), ADDON_ROOT "/%s", id);
    snprintf(mfile, sizeof(mfile), "%s/" ADDON_WCA_MANIFEST, old);

    bool old_mf = filesystem_exists(mfile);
    bool exists = filesystem_exists(dir);

    snprintf(mfile, sizeof(mfile), "%s/" ADDON_WCA_MANIFEST, dir);

    addon_recover_t act = addon_recover_action(exists, exists &&
                                               filesystem_exists(mfile),
                                               old_mf);

    if (act != ADDON_RECOVER_DISCARD)
    {
        if (act == ADDON_RECOVER_REPLACE)
        {
            ESP_LOGW(TAG, "%s: a folder with no manifest.json is replaced "
                     "by the old one", id);
            addon_install_discard(dir);
        }

        if (filesystem_rename(old, dir) == ESP_OK)
        {
            ESP_LOGW(TAG, "%s: an interrupted install was undone", id);
        }
        else
        {
            ESP_LOGW(TAG, "%s: the old folder could not be put back", id);
        }

        return;
    }

    addon_install_discard(old);
}

void addon_install_recover(void)
{
    olds_t *o = heap_caps_calloc(1, sizeof(*o), MALLOC_CAP_SPIRAM);

    if (o != NULL && filesystem_list(ADDON_ROOT, on_old, o) == ESP_OK)
    {
        for (size_t i = 0; i < o->n; i++)
        {
            recover_one(o->name[i]);
        }
    }

    heap_caps_free(o);

    if (filesystem_exists(ADDON_INST_DIR))
    {
        (void)filesystem_delete_tree(ADDON_INST_DIR, NULL);
    }
}

/* the version a slot runs (addon_uninstall.h) */
bool addon_slot_version(const char *id, char *out, size_t cap)
{
    bool found = false;

    addon_lock();

    for (size_t i = 0; i < addon_slot_count() && !found; i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) == 0 && s->state != ADDON_STATE_REMOVED &&
            s->man.version[0] != '\0')
        {
            snprintf(out, cap, "%s", s->man.version);
            found = true;
        }
    }

    addon_unlock();
    return found;
}
