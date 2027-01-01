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
 * @file addon_uninstall.c
 * @brief Settings on install and uninstall (2026-12-18, the API half):
 *        DELETE /api/addons/<id>?settings=keep|delete takes an add-on off
 *        the device, DELETE /api/addons/<id>/settings removes its saved
 *        settings, and the leftovers (a saved section whose add-on has no
 *        folder) are listed for GET /api/addons. The rules are pure, in
 *        addon_settings_check.c.
 *
 * Found on the car: deleting an add-on's files left its settings section,
 * a reinstall picked the old values up without a word, and before the
 * add-on loaded its section could not be reset (the settings API answers
 * 404 for a name nothing registers).
 */
#include "addon_manager_private.h"
#include "addon_uninstall.h"
#include "addon_disable.h"
#include "addon_ble_pick.h"
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "filesystem.h"
#include "security_log.h"
#include "settings_manager.h"

#define STORED_MAX   48         /* saved add-on sections looked at         */
#define FOLDERS_MAX  32         /* add-on folders looked at                */
#define LEFTOVER_MAX 24

#define ADDON_SD_FMT_LEFT "the add-on was uninstalled, but its folder on the SD " \
                          "card could not be removed: remove /sd/addons/%s " \
                          "from the card"

static const char *TAG = "addon_manager";

typedef struct
{
    char   name[FOLDERS_MAX][ADDON_ID_LEN];
    size_t n;
} folders_t;

static esp_err_t on_folder(const char *name, bool is_dir, size_t size,
                           void *ctx)
{
    folders_t *f = ctx;

    (void)size;

    if (is_dir && f->n < FOLDERS_MAX && strlen(name) < ADDON_ID_LEN)
    {
        memcpy(f->name[f->n++], name, strlen(name) + 1);
    }

    return ESP_OK;
}

size_t addon_leftovers(addon_leftover_t *out, size_t max)
{
    settings_stored_t *st = heap_caps_calloc(STORED_MAX, sizeof(*st),
                                             MALLOC_CAP_SPIRAM);
    folders_t *fo = heap_caps_calloc(1, sizeof(*fo), MALLOC_CAP_SPIRAM);
    const char **sec = heap_caps_calloc(STORED_MAX, sizeof(*sec),
                                        MALLOC_CAP_SPIRAM);
    const char **dir = heap_caps_calloc(FOLDERS_MAX, sizeof(*dir),
                                        MALLOC_CAP_SPIRAM);
    size_t n = 0;

    if (st != NULL && fo != NULL && sec != NULL && dir != NULL)
    {
        size_t ns = settings_manager_stored_list("addon_", st, STORED_MAX);
        size_t idx[STORED_MAX];

        (void)filesystem_list(ADDON_ROOT, on_folder, fo);

        for (size_t i = 0; i < ns; i++)
        {
            sec[i] = st[i].name;
        }

        for (size_t i = 0; i < fo->n; i++)
        {
            dir[i] = fo->name[i];
        }

        size_t k = addon_leftover_pick(sec, ns, dir, fo->n, idx,
                                       (max < STORED_MAX) ? max : STORED_MAX);

        for (; n < k; n++)
        {
            snprintf(out[n].id, sizeof(out[n].id), "%s",
                     st[idx[n]].name + 6);          /* past "addon_" */
            out[n].bytes = st[idx[n]].bytes;
        }
    }

    heap_caps_free(st);
    heap_caps_free(fo);
    heap_caps_free(sec);
    heap_caps_free(dir);
    return n;
}

size_t addon_leftovers_json(char *buf, size_t cap)
{
    addon_leftover_t left[LEFTOVER_MAX];
    size_t n = addon_leftovers(left, LEFTOVER_MAX);
    size_t len = (size_t)snprintf(buf, cap, "\"leftover_settings\":[");

    for (size_t i = 0; i < n && len < cap; i++)
    {
        len += (size_t)snprintf(buf + len, cap - len,
                                "%s{\"id\":\"%s\",\"bytes\":%u}", i ? "," : "",
                                left[i].id, (unsigned)left[i].bytes);
    }

    if (len < cap)
    {
        len += (size_t)snprintf(buf + len, cap - len, "]");
    }

    return (len < cap) ? len : cap - 1;
}

/* ---- DELETE /api/addons/<id>[/settings] --------------------------------- */

esp_err_t addon_send_json(httpd_req_t *req, const char *status,
                          const char *a, const char *id, const char *b)
{
    char body[160];     /* an id is 15 of a-z 0-9 _: nothing to escape */

    snprintf(body, sizeof(body), "%s%s%s", a, id, b);
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

esp_err_t addon_send_error(httpd_req_t *req, const char *status,
                           const char *sentence)
{
    /* 2026-12-30: a sentence may quote the package (a manifest value, a tar
       entry name): escape it, and keep the closing quote when it is long */
    char body[320];
    size_t n = (size_t)snprintf(body, sizeof(body), "{\"error\":\"");

    for (const char *c = (sentence != NULL) ? sentence : ""; *c != '\0'; c++)
    {
        unsigned char u = (unsigned char)*c;

        if (n + 8 >= sizeof(body))
        {
            break;
        }

        if (u == '"' || u == '\\')
        {
            body[n++] = '\\';
            body[n++] = (char)u;
        }
        else if (u < 0x20)
        {
            n += (size_t)snprintf(body + n, sizeof(body) - n, "\\u%04x", u);
        }
        else
        {
            body[n++] = (char)u;
        }
    }

    snprintf(body + n, sizeof(body) - n, "\"}");
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* the add-on's slot that is not removed, or -1 */
static int find_slot(const char *id)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        const addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) == 0 && s->state != ADDON_STATE_REMOVED)
        {
            return (int)i;
        }
    }

    return -1;
}

/* the saved settings section of @p id removed (and logged when it was) */
static esp_err_t drop_settings(const char *id)
{
    char name[ADDON_SETTINGS_NAME_LEN + 8];

    snprintf(name, sizeof(name), "addon_%s", id);

    esp_err_t err = settings_manager_stored_remove(name);

    if (err == ESP_OK)
    {
        security_log_event(SECURITY_LOG_SETTINGS, SECURITY_LOG_VIA_HTTP, NULL,
                           name);
        ESP_LOGI(TAG, "%s: saved settings deleted", id);
    }

    return err;
}

static esp_err_t delete_settings(httpd_req_t *req, const char *id)
{
    int slot = find_slot(id);
    esp_err_t err;

    /* 2026-12-24: an installed add-on (running, disabled, or any state but
       removed) keeps its settings: they are read at its start and a reset
       would only reach the live copy */
    if (slot >= 0)
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_INSTALLED);
    }

    err = drop_settings(id);

    if (err == ESP_ERR_NOT_FOUND)
    {
        return addon_send_error(req, "404 Not Found", ADDON_ERR_NO_SETTINGS);
    }

    if (err != ESP_OK)
    {
        return addon_send_error(req, "500 Internal Server Error",
                          "the saved settings could not be deleted: try again");
    }

    return addon_send_json(req, "200 OK", "{\"removed\":\"", id,
                     "\",\"settings\":\"deleted\"}");
}

static esp_err_t uninstall(httpd_req_t *req, const char *id,
                           addon_settings_mode_t mode)
{
    char path[sizeof(ADDON_ROOT) + ADDON_ID_LEN + 2];
    char old[sizeof(ADDON_ROOT) + sizeof(ADDON_OLD_PREFIX) + ADDON_ID_LEN + 2];
    int slot = find_slot(id);
    uint32_t files = 0;
    esp_err_t err;

    snprintf(path, sizeof(path), ADDON_ROOT "/%s", id);

    if (slot < 0 && !filesystem_exists(path))
    {
        return addon_send_error(req, "404 Not Found", ADDON_ERR_NO_ADDON);
    }

    /* 2026-12-29: the folder lock is not held over the stop (the add-on's
       task takes it to write kv.json): look first, so a busy folder is
       refused before the add-on is stopped */
    /* 2026-12-29: an install and an uninstall of one add-on do not mix */
    if (addon_install_busy())
    {
        return addon_send_error(req, "409 Conflict", ADDON_WCA_ERR_BUSY);
    }

    if (!addon_folder_trylock())
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_FILES_BUSY);
    }

    addon_folder_unlock();

    if (slot >= 0)
    {
        err = addon_manager_remove((uint8_t)slot);

        if (err != ESP_OK)
        {
            return (err == ESP_ERR_INVALID_STATE)
                ? addon_send_error(req, "409 Conflict",
                             "another add-on is being uninstalled: try again")
                : addon_send_error(req, "500 Internal Server Error",
                             "the add-on did not stop in time: try again");
        }
    }

    /* the add-on is stopped: nothing of the task writes here now. Taken
       again for the removal; the add-on is stopped already, so a 409 here
       is answered by the same request again */
    if (!addon_folder_trylock())
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_FILES_BUSY);
    }

    if (addon_install_busy())
    {
        char msg[ADDON_ID_LEN + sizeof(ADDON_WCA_FMT_STOPPED_BUSY)];

        addon_folder_unlock();
        snprintf(msg, sizeof(msg), ADDON_WCA_FMT_STOPPED_BUSY, id);
        return addon_send_error(req, "409 Conflict", msg);
    }

    /* 2026-12-29: an upgrade's .old_<id> goes too (first: the folder is
       the last to go, and a boot would put .old_<id> back) */
    snprintf(old, sizeof(old), ADDON_ROOT "/" ADDON_OLD_PREFIX "%s", id);

    if (filesystem_exists(old) && !addon_install_discard(old))
    {
        char msg[ADDON_ID_LEN + sizeof(ADDON_WCA_FMT_OLD_KEPT)];

        addon_folder_unlock();
        snprintf(msg, sizeof(msg), ADDON_WCA_FMT_OLD_KEPT, id);
        return addon_send_error(req, "500 Internal Server Error", msg);
    }

    err = filesystem_delete_tree(path, &files);

    /* 2026-12-30: with the settings its data on the card goes too (keep:
       "keep my data", the folder stays). Under the folder lock: a reinstall
       of the same id cannot start writing there first (2026-12-31) */
    esp_err_t sd_err = ESP_ERR_NOT_FOUND;
    uint32_t sd_files = 0;

    if ((err == ESP_OK || err == ESP_ERR_NOT_FOUND) &&
        mode == ADDON_SETTINGS_DELETE)
    {
        sd_err = addon_sd_drop_folder(id, &sd_files);
    }
    addon_folder_unlock();

    if (err != ESP_OK && err != ESP_ERR_NOT_FOUND)
    {
        ESP_LOGW(TAG, "%s: its files could not all be removed (%s)", id,
                 esp_err_to_name(err));
        addon_off_audit(id, ADDON_AUDIT_PARTLY_REMOVED, req);
        return addon_send_error(req, "500 Internal Server Error",
                          "the add-on's files could not all be removed: try again");
    }

    if (mode == ADDON_SETTINGS_DELETE)
    {
        err = drop_settings(id);

        if (err != ESP_OK && err != ESP_ERR_NOT_FOUND)
        {
            addon_off_audit(id, ADDON_AUDIT_PARTLY_REMOVED, req);
            return addon_send_error(req, "500 Internal Server Error",
                              "the add-on was uninstalled, but its saved "
                              "settings could not be deleted: delete them "
                              "from the saved settings list");
        }
    }

    /* no card mounted: the folder stays, said in the log and the answer */
    bool sd_left = (sd_err == ESP_ERR_INVALID_STATE);

    if (sd_left)
    {
        ESP_LOGW(TAG, "%s: the card is not mounted, /sd/addons/%s stays", id, id);
    }
    else if (sd_err != ESP_OK && sd_err != ESP_ERR_NOT_FOUND)
    {
        char msg[ADDON_ID_LEN + sizeof(ADDON_SD_FMT_LEFT)];

        addon_off_audit(id, ADDON_AUDIT_PARTLY_REMOVED, req);
        snprintf(msg, sizeof(msg), ADDON_SD_FMT_LEFT, id);
        return addon_send_error(req, "500 Internal Server Error", msg);
    }
    else
    {
        files += sd_files;
    }

    addon_off_audit(id, ADDON_AUDIT_UNINSTALLED, req);     /* 2026-12-24 */
    ESP_LOGI(TAG, "%s uninstalled (%u %s removed, settings %s)", id,
             (unsigned)files, files == 1 ? "file" : "files",
             (mode == ADDON_SETTINGS_DELETE) ? "deleted" : "kept");
    return addon_send_json(req, "200 OK", "{\"removed\":\"", id,
                     (mode != ADDON_SETTINGS_DELETE)
                     ? "\",\"settings\":\"kept\"}"
                     : sd_left
                     ? "\",\"settings\":\"deleted\",\"sd\":\"not_mounted\"}"
                     : "\",\"settings\":\"deleted\"}");
}

esp_err_t addon_delete_handler(httpd_req_t *req)
{
    char id[32];
    const char *query;
    addon_route_t route = addon_route_parse(req->uri, id, sizeof(id), &query);
    addon_settings_mode_t mode = ADDON_SETTINGS_NONE;

    /* 2026-12-31: the device picker's search ends */
    if (route == ADDON_ROUTE_FIND)
    {
        return addon_pick_delete(req, id);
    }

    /* the disable and enable routes are POST: not a DELETE (2026-12-24) */
    if (route != ADDON_ROUTE_UNINSTALL && route != ADDON_ROUTE_SETTINGS)
    {
        return addon_send_error(req, "404 Not Found", "no such route");
    }

    if (!addon_id_ok(id))
    {
        return addon_send_error(req, "400 Bad Request", ADDON_ERR_ID);
    }

    if (route == ADDON_ROUTE_SETTINGS)
    {
        return delete_settings(req, id);
    }

    const char *bad = addon_uninstall_query(query, &mode);

    return (bad != NULL) ? addon_send_error(req, "400 Bad Request", bad)
                         : uninstall(req, id, mode);
}
