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
 * @file addon_ble_pick_http.c
 * @brief /api/addons/<id>/find (2026-12-31): POST starts the device picker's
 *        search for one of the add-on's ble_device settings (202), GET gives
 *        its state and the devices found so far (and counts as the page still
 *        watching), DELETE ends it. Any installed add-on with such a setting,
 *        running or not. The state is addon_ble_pick.c, the rules and the JSON
 *        addon_ble_pick_core.c.
 */
#include "addon_ble_pick.h"
#include "addon_restart.h"
#include "addon_uninstall.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"

#define BODY_MAX 128

static esp_err_t send_json(httpd_req_t *req, const char *status, const char *body)
{
    httpd_resp_set_status(req, status);
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* the add-on of @p id, or NULL once the error is sent (in @p sent) */
static addon_slot_t *find_addon(httpd_req_t *req, const char *id, esp_err_t *sent)
{
    if (!addon_id_ok(id))
    {
        *sent = addon_send_error(req, "400 Bad Request", ADDON_ERR_ID);
        return NULL;
    }

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) != 0)
        {
            continue;
        }

        addon_lock();

        addon_state_t st = s->state;

        addon_unlock();

        if (st != ADDON_STATE_INVALID && st != ADDON_STATE_REMOVED)
        {
            return s;
        }
    }

    *sent = addon_send_error(req, "404 Not Found", ADDON_ERR_NO_ADDON);
    return NULL;
}

/* the body's "key" into @p key (31 characters at most); false: none */
static bool body_key(httpd_req_t *req, char *key, size_t cap)
{
    char buf[BODY_MAX];
    size_t got = 0;

    if (req->content_len == 0 || req->content_len >= sizeof(buf))
    {
        return false;
    }

    while (got < req->content_len)
    {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);

        if (r <= 0)
        {
            return false;
        }

        got += (size_t)r;
    }

    buf[got] = '\0';

    cJSON *root = cJSON_Parse(buf);
    const cJSON *k = cJSON_GetObjectItemCaseSensitive(root, "key");
    bool ok = cJSON_IsString(k) && k->valuestring != NULL && k->valuestring[0] != '\0';

    if (ok)
    {
        snprintf(key, cap, "%s", k->valuestring);
    }

    cJSON_Delete(root);
    return ok;
}

esp_err_t addon_pick_post(httpd_req_t *req, const char *id)
{
    esp_err_t sent = ESP_OK;
    addon_slot_t *s = find_addon(req, id, &sent);
    char key[32];
    char msg[96];

    if (s == NULL)
    {
        return sent;
    }

    if (!body_key(req, key, sizeof(key)))
    {
        return addon_send_error(req, "400 Bad Request", ADDON_PICK_ERR_KEY);
    }

    int at = addon_pick_find(&s->man.hooks, key);

    if (at < 0)
    {
        addon_pick_msg_not_device(msg, sizeof(msg), key, id);
        return addon_send_error(req, "400 Bad Request", msg);
    }

    /* recovery mode, or no add-on ran: addon_run is not there to start it */
    if (!addon_manager_has_task())
    {
        return addon_send_error(req, "409 Conflict", ADDON_PICK_ERR_NO_TASK);
    }

    const char *why = addon_pick_ready();
    char err[160];

    if (why != NULL)
    {
        return addon_send_error(req, "409 Conflict", why);
    }

    if (!addon_pick_start(addon_slot_index(s), key, &s->man.hooks.pick[at], err,
                          sizeof(err)))
    {
        return addon_send_error(req, "409 Conflict", err);
    }

    char body[96];

    (void)addon_pick_json_started(body, sizeof(body), key, ADDON_PICK_RUN_S);
    return send_json(req, "202 Accepted", body);
}

/* the snapshot and its JSON in one block */
typedef struct
{
    addon_pick_snap_t snap;
    char              json[ADDON_PICK_JSON_MAX];
} answer_t;

esp_err_t addon_pick_get(httpd_req_t *req, const char *id)
{
    esp_err_t sent = ESP_OK;
    addon_slot_t *s = find_addon(req, id, &sent);

    if (s == NULL)
    {
        return sent;
    }

    answer_t *a = heap_caps_malloc(sizeof(*a), MALLOC_CAP_SPIRAM);

    if (a == NULL)
    {
        return addon_send_error(req, "500 Internal Server Error", ADDON_PICK_ERR_NO_MEM);
    }

    addon_pick_snapshot(addon_slot_index(s), &a->snap);

    esp_err_t err;

    if (addon_pick_json(a->json, sizeof(a->json), &a->snap.v) == 0)
    {
        err = addon_send_error(req, "500 Internal Server Error", ADDON_PICK_ERR_NO_MEM);
    }
    else
    {
        err = send_json(req, "200 OK", a->json);
    }

    heap_caps_free(a);
    return err;
}

esp_err_t addon_pick_delete(httpd_req_t *req, const char *id)
{
    esp_err_t sent = ESP_OK;
    addon_slot_t *s = find_addon(req, id, &sent);

    if (s == NULL)
    {
        return sent;
    }

    addon_pick_stop(addon_slot_index(s));
    return send_json(req, "200 OK", "{\"scanning\":false}");
}
