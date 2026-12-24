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
 * @file api_http_recovery.c
 * @brief Recovery mode over HTTP (restart_tracker, "Recovery mode"):
 *        `GET /api/recovery`, `POST /api/recovery/clear`, and the
 *        `recovery` object of `GET /api/status`.
 */
#include <stdio.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"

#include "http_server_manager.h"
#include "restart_tracker.h"

#include "api_http_private.h"

static const char *TAG = "api_http";

void api_recovery_add_status(cJSON *resp)
{
    restart_tracker_recovery_t rec;
    cJSON *o = cJSON_AddObjectToObject(resp, "recovery");

    if (o == NULL)
    {
        return;
    }

    if (restart_tracker_get_recovery(&rec) != ESP_OK)
    {
        memset(&rec, 0, sizeof(rec)); /* not decided (no add-on engine) */
    }

    const char *source = "";

    if (rec.active)
    {
        source = rec.by_file ? "file"
                 : rec.by_user ? "user"
                 : rec.by_report ? "crash_report"
                 : rec.by_latch ? "latched"
                 : "crash_streak";
    }

    cJSON_AddBoolToObject(o, "active", rec.active);
    /* 0 nothing held, 1 the add-ons, 2 the add-ons and the rules */
    cJSON_AddNumberToObject(o, "level", rec.level);
    cJSON_AddBoolToObject(o, "addons_held", rec.level >= 1U);
    cJSON_AddBoolToObject(o, "rules_held", rec.level >= 2U);
    cJSON_AddStringToObject(o, "reason", rec.reason);
    /* the brake's quick crashes in a row before this start */
    cJSON_AddNumberToObject(o, "failed_boots", rec.streak);
    cJSON_AddStringToObject(o, "source", source);
    /* level 2 holds until a user clears it */
    cJSON_AddBoolToObject(o, "latched", rec.latched);
    cJSON_AddStringToObject(o, "task", rec.task);
    /* when the crash report was stored (unix s; 0 unknown) */
    cJSON_AddNumberToObject(o, "since", (double)rec.report_unix);
}

static esp_err_t recovery_get_handler(httpd_req_t *req)
{
    cJSON *resp = cJSON_CreateObject();

    api_recovery_add_status(resp);

    cJSON *inner = cJSON_DetachItemFromObject(resp, "recovery");

    cJSON_Delete(resp);
    return api_send_json(req, inner);
}

static esp_err_t recovery_clear_handler(httpd_req_t *req)
{
    restart_tracker_recovery_t rec;

    if (restart_tracker_get_recovery(&rec) != ESP_OK || !rec.active)
    {
        return api_send_error(req, "409 Conflict",
                              "recovery mode is not active");
    }

    const char *held = restart_tracker_held();

    if (held != NULL)
    {
        char msg[160];

        snprintf(msg, sizeof(msg), "not now: %s. Try again in a minute", held);
        return api_send_error(req, "409 Conflict", msg);
    }

    esp_err_t err = restart_tracker_recovery_clear(
        RESTART_TRACKER_SOURCE_WEB_UI);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "recovery clear failed: %s", esp_err_to_name(err));
        return api_send_error(req, "500 Internal Server Error",
                              "recovery mode could not be cleared: try again");
    }

    ESP_LOGW(TAG, "recovery mode cleared via /api/recovery/clear: "
             "restarting");

    cJSON *resp = cJSON_CreateObject();

    cJSON_AddBoolToObject(resp, "cleared", true);
    cJSON_AddBoolToObject(resp, "restarting", true);
    err = api_send_json(req, resp);
    api_schedule_reboot(RESTART_TRACKER_PLANNED_REASON_USER_REQUEST,
                        RESTART_TRACKER_SOURCE_WEB_UI, 0);
    return err;
}

esp_err_t api_http_register_recovery(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/recovery/clear", .method = HTTP_POST,
          .handler = recovery_clear_handler }, /* exact before the GET */
        { .uri = "/api/recovery", .method = HTTP_GET,
          .handler = recovery_get_handler },
    };

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}
