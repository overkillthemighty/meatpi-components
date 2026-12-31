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
 * @file addon_ui.c
 * @brief GET /api/addons/<id>/ui (2026-12-28): the add-on's ui.json, the
 *        description of its settings page, streamed unparsed from
 *        /data/addons/<id>/ui.json in 1 KB chunks. It works for any
 *        add-on folder (running, stopped, crashed or disabled). The
 *        refusals are pure, addon_ui_verdict() in addon_settings_check.c.
 */
#include "addon_ble_pick.h"
#include "addon_disable.h"
#include "addon_manager_private.h"
#include "addon_uninstall.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "filesystem.h"

#define UI_CHUNK 1024

static const char *TAG = "addon_manager";

static esp_err_t stream(httpd_req_t *req, const char *path)
{
    FILE *f = filesystem_open(path, "rb");
    char *chunk = heap_caps_malloc(UI_CHUNK, MALLOC_CAP_SPIRAM);

    if (f == NULL || chunk == NULL)
    {
        heap_caps_free(chunk);

        if (f != NULL)
        {
            filesystem_fclose(f);
        }

        return addon_send_error(req, "500 Internal Server Error",
                                "ui.json could not be read: try again");
    }

    esp_err_t err = ESP_OK;
    size_t n;

    httpd_resp_set_type(req, "application/json");

    while (err == ESP_OK && (n = filesystem_fread(chunk, UI_CHUNK, f)) > 0)
    {
        err = httpd_resp_send_chunk(req, chunk, (ssize_t)n);
    }

    if (err == ESP_OK)
    {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    else
    {
        ESP_LOGW(TAG, "GET %s cut short: %s", req->uri, esp_err_to_name(err));
    }

    heap_caps_free(chunk);
    filesystem_fclose(f);
    return err;
}

esp_err_t addon_ui_handler(httpd_req_t *req)
{
    char id[32];
    const char *query;
    addon_route_t route = addon_route_parse(req->uri, id, sizeof(id), &query);

    if (route == ADDON_ROUTE_FIND)
    {
        return addon_pick_get(req, id);         /* 2026-12-31, the device picker */
    }

    if (route != ADDON_ROUTE_UI)
    {
        return addon_send_error(req, "404 Not Found", "no such route");
    }

    if (!addon_id_ok(id))
    {
        return addon_send_error(req, "400 Bad Request", ADDON_ERR_ID);
    }

    /* sized from id's buffer, not ADDON_ID_LEN: the compiler cannot see
       that addon_id_ok() bounded it, and -Werror=format-truncation */
    char dir[sizeof(ADDON_ROOT) + sizeof(id) + 1];
    char path[sizeof(ADDON_ROOT) + sizeof(id) + sizeof(ADDON_UI_FILE) + 1];
    size_t size = 0;

    snprintf(dir, sizeof(dir), ADDON_ROOT "/%s", id);
    snprintf(path, sizeof(path), ADDON_ROOT "/%s/" ADDON_UI_FILE, id);

    bool folder = filesystem_exists(dir);
    bool file = folder && filesystem_size(path, &size) == ESP_OK;
    const char *sentence;
    int status = addon_ui_verdict(folder, file, size, addon_ui_max(), &sentence);

    if (status != 0)
    {
        return addon_send_error(req, (status == 413) ? "413 Payload Too Large"
                                                     : "404 Not Found",
                                sentence);
    }

    return stream(req, path);
}
