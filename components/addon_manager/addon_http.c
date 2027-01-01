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
 * @file addon_http.c
 * @brief GET /api/addons (and the routes of DELETE /api/addons/<id>, whose
 *        handler is addon_uninstall.c, and of POST ./disable and
 *        ./enable, addon_disable.c; GET ./ui, addon_ui.c): every add-on the engine found, its
 *        state, why it stopped, its PSRAM and its CPU duty, and what it offers the
 *        firmware (its statuses, actions, values and settings). Written
 *        without cJSON, one chunk an add-on.
 */
#include "addon_manager_private.h"
#include "addon_uninstall.h"
#include "addon_disable.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "addon_ble.h"
#include "ble_manager.h"
#include "http_server_manager.h"
#include "interface_manager.h"
#include "restart_tracker.h"

/* one add-on: its 16 values of 47 characters escaped at worst fit; an
   add-on that would not is sent without its hooks ("hooks_omitted") */
#define ADDON_JSON_MAX  (8 * 1024)

static const char *TAG = "addon_manager";

static esp_err_t list_handler(httpd_req_t *req)
{
    addon_info_t *list = heap_caps_calloc(ADDON_MAX, sizeof(addon_info_t),
                                          MALLOC_CAP_SPIRAM);
    addon_hooks_view_t *view = heap_caps_malloc(sizeof(*view),
                                                MALLOC_CAP_SPIRAM);
    addon_out_t o = { heap_caps_malloc(ADDON_JSON_MAX, MALLOC_CAP_SPIRAM),
                ADDON_JSON_MAX, 0 };
    esp_err_t err = ESP_OK;

    if (list == NULL || view == NULL || o.buf == NULL)
    {
        heap_caps_free(list);
        heap_caps_free(view);
        heap_caps_free(o.buf);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "oom");
    }

    size_t n = addon_manager_list(list, ADDON_MAX);

    httpd_resp_set_type(req, "application/json");
    o.len = (size_t)snprintf(o.buf, o.cap, "{\"addons\":[");

    bool first = true;

    for (size_t i = 0; i < n && err == ESP_OK; i++)
    {
        addon_reg_view((uint8_t)i, view);

        addon_part_t part = addon_json_part(&o, &list[i], view, first);

        if (part == ADDON_PART_NONE)
        {
            ESP_LOGW(TAG, "GET /api/addons: %s left out", list[i].id);
            continue;                   /* cannot happen: its base is small */
        }

        if (part == ADDON_PART_NO_HOOKS)
        {
            ESP_LOGW(TAG, "GET /api/addons: %s's hooks left out (over %u "
                     "bytes)", list[i].id, (unsigned)ADDON_JSON_MAX);
        }

        /* one chunk an add-on (the first with the answer's head) */
        first = false;
        err = httpd_resp_send_chunk(req, o.buf, (ssize_t)o.len);
        o.len = 0;
    }

    if (err == ESP_OK)
    {
        /* recovery mode's reason, "" when nothing is held (2026-12-18) */
        restart_tracker_recovery_t rec;
        char hold[sizeof(rec.reason)] = "";

        if (restart_tracker_get_recovery(&rec) == ESP_OK && rec.active)
        {
            for (size_t k = 0; k + 1 < sizeof(hold) && rec.reason[k]; k++)
            {
                char c = rec.reason[k];

                hold[k] = (c == '"' || c == '\\' || (unsigned char)c < 0x20)
                              ? '?' : c;
                hold[k + 1] = '\0';
            }
        }

        /* the saved settings no folder explains (2026-12-18) */
        /* after the head when no add-on took it with its chunk (none installed) */
        int w = (int)o.len;

        w += snprintf(o.buf + w, o.cap - (size_t)w, "],");

        w += (int)addon_leftovers_json(o.buf + w, o.cap - (size_t)w);
        w += snprintf(o.buf + w, o.cap - (size_t)w,
                      ",\"max\":%d,\"hold\":\"%s\"", ADDON_MAX, hold);

        /* the add-ons' Bluetooth needs against its settings (2026-12-28) */
        addon_bc_env_t env =
        {
            .ble_enabled = ble_manager_is_enabled(),
            .lean_profile = strcmp(ble_manager_ram_profile(), "lean") == 0,
            .ap_ble_exclusive = interface_manager_ap_ble_exclusive(),
        };
        /* 8 rows of 400 bytes: in PSRAM, not on the HTTP task's stack (2026-12-30);
           the server runs one handler at a time */
        static addon_bc_finding_t found[ADDON_BC_MAX] EXT_RAM_BSS_ATTR;
        size_t nf = addon_ble_check_infos(list, n, &env, found, ADDON_BC_MAX);

        o.len = (size_t)w;
        addon_json_ble_check(&o, found, nf);

        if (o.len + 1 < o.cap)
        {
            o.buf[o.len++] = '}';
        }

        err = httpd_resp_send_chunk(req, o.buf, (ssize_t)o.len);
    }

    if (err == ESP_OK)
    {
        err = httpd_resp_send_chunk(req, NULL, 0);
    }
    else
    {
        /* the connection failed: nothing more can reach the client */
        ESP_LOGW(TAG, "GET /api/addons cut short: %s", esp_err_to_name(err));
    }

    heap_caps_free(list);
    heap_caps_free(view);
    heap_caps_free(o.buf);
    return err;
}

esp_err_t addon_http_register(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/addons", .method = HTTP_GET,
          .handler = list_handler },
        /* the settings page's ui.json (2026-12-28, addon_ui.c) */
        { .uri = "/api/addons/*", .method = HTTP_GET,
          .handler = addon_ui_handler },
        /* uninstall, and the saved settings (addon_uninstall.c) */
        { .uri = "/api/addons/*", .method = HTTP_DELETE,
          .handler = addon_delete_handler },
        /* disable and enable (2026-12-24, addon_disable.c) */
        { .uri = "/api/addons/*", .method = HTTP_POST,
          .handler = addon_toggle_handler },
    };

    esp_err_t err = http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "/api/addons routes not registered: %s",
                 esp_err_to_name(err));
    }

    return err;
}
