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
 * @file addon_load.c
 * @brief Reading an add-on's files: its main file into a VM (start_one) and
 *        its manifest at boot (read_manifest). Moved out of addon_manager.c
 *        (2026-12-24) to keep that file under 700 lines; the code is the
 *        same, but for the disabled flag (read_manifest).
 */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "filesystem.h"

#include "addon_manager_private.h"
#include "addon_uninstall.h"
#include "addon_disable.h"

static const char *TAG = "addon_manager";

static char s_path[64] EXT_RAM_BSS_ATTR;
static char s_json[ADDON_MANIFEST_MAX] EXT_RAM_BSS_ATTR;

static esp_err_t read_file(const addon_slot_t *s, const char *file,
                           char **out, size_t *len, size_t max)
{
    size_t size = 0;

    snprintf(s_path, sizeof(s_path), ADDON_ROOT "/%s/%s", s->dir, file);

    esp_err_t err = filesystem_size(s_path, &size);

    if (err != ESP_OK)
    {
        return err;
    }

    if (size > max)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    char *buf = (*out != NULL) ? *out
                               : heap_caps_malloc(size + 1, MALLOC_CAP_SPIRAM);

    if (buf == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    err = filesystem_read(s_path, buf, size + 1, len);

    if (err != ESP_OK && buf != *out)
    {
        heap_caps_free(buf);
        return err;
    }

    *out = buf;
    return err;
}

void addon_start_one(addon_slot_t *s)
{
    char *src = NULL;
    size_t len = 0;
    esp_err_t err = read_file(s, s->man.main, &src, &len, ADDON_SRC_MAX);

    if (err != ESP_OK)
    {
        snprintf(s->detail, sizeof(s->detail), "%s %s", s->man.main,
                 (err == ESP_ERR_INVALID_SIZE) ? "is larger than 96 KB"
                 : (err == ESP_ERR_NOT_FOUND) ? "is missing"
                 : "could not be read");
        s->restart_ms = 0;
        addon_set_state(s, ADDON_STATE_INVALID, ADDON_REASON_LOAD, s->detail);
        ESP_LOGW(TAG, "%s not started: %s", s->man.id, s->detail);
        return;
    }

    s->detail[0] = '\0';
    s->warnings = 0;
    s->serial_why[0] = '\0';
    s->sd.scanned = false;              /* its folder is counted again */
    s->undeclared_warned = false;
    s->src_total = (uint32_t)len;       /* load() adds to it, 96 KB in all */
    addon_kv_open(s);

    addon_reason_t why = addon_vm_start(s, src, len);

    heap_caps_free(src);

    if (why != ADDON_REASON_NONE)
    {
        addon_crash(s, why);
        return;
    }

    s->started_ms = addon_now_ms();
    s->restart_ms = 0;
    addon_set_state(s, ADDON_STATE_RUNNING, ADDON_REASON_NONE, "");
    addon_lock();
    addon_hs_start(&s->hs);             /* rules' actions are taken now */
    addon_unlock();
    ESP_LOGI(TAG, "%s %s running (%u of %u KB of PSRAM, %u bytes compiled "
             "in %u ms)", s->man.id, s->man.version,
             (unsigned)(s->mem.used / 1024), (unsigned)s->man.psram_kb,
             (unsigned)len, (unsigned)s->compile_ms);
}

/* Register what the add-on offers and set its first state. Its id or a
   status may be the firmware's (its events would speak for a component), or
   it asks for more than is free: refused whole, nothing of it registered
   (s->detail says why). With a flag file (2026-12-24) it is disabled: only
   its settings are registered, so they stay readable and editable, and a
   rule that names anything else of it finds nothing, as for an add-on that
   is not installed. */
static bool accept(addon_slot_t *s)
{
    bool off = addon_off_load(s);

    if (!(off ? addon_reg_settings(s) : addon_reg_hooks(s)))
    {
        return false;
    }

    if (off)
    {
        s->state = ADDON_STATE_DISABLED;    /* its reason and detail: the file */
        ESP_LOGI(TAG, "%s is disabled by %s: not started", s->man.id,
                 addon_off_by_name((addon_off_by_t)s->off_by));
        return true;
    }

    s->state = ADDON_STATE_LOADED;
    s->reason = ADDON_REASON_NONE;
    s->detail[0] = '\0';
    return true;
}

/** Accept or refuse the add-on in folder @p dir (boot, main's task). */
void addon_read_manifest(addon_slot_t *s)
{
    char *json = s_json;
    size_t len = 0;
    esp_err_t err = read_file(s, "manifest.json", &json, &len,
                              ADDON_MANIFEST_MAX - 1);

    s->state = ADDON_STATE_INVALID;
    s->reason = ADDON_REASON_MANIFEST;
    snprintf(s->man.id, sizeof(s->man.id), "%s", s->dir);

    if (err != ESP_OK)
    {
        snprintf(s->detail, sizeof(s->detail), "manifest.json %s",
                 (err == ESP_ERR_INVALID_SIZE) ? "is larger than 4 KB"
                 : (err == ESP_ERR_NOT_FOUND) ? "is missing"
                 : "could not be read");
    }
    else if (addon_manifest_parse(json, len, &s->man, s->detail,
                                  sizeof(s->detail)) != ESP_OK)
    {
        snprintf(s->man.id, sizeof(s->man.id), "%s", s->dir);
    }
    else if (strcmp(s->man.id, s->dir) != 0)
    {
        snprintf(s->detail, sizeof(s->detail), "its id is not the name of "
                 "its folder");
    }
    else if (accept(s))
    {
        return;
    }

    ESP_LOGW(TAG, "%s refused: %s", s->dir, s->detail);
}

