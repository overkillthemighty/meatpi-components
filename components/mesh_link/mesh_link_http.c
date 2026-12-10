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
 * @file mesh_link_http.c
 * @brief GET /api/mesh (session, counters, recent DMs) and POST
 *        /api/mesh/send {to, text, ack?} (a test send).
 */
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"

#include "http_server_manager.h"

#include "mesh_link.h"
#include "mesh_link_private.h"

#define ML_BODY_MAX 512

static esp_err_t send_json(httpd_req_t *req, cJSON *o, const char *status)
{
    char *s = cJSON_PrintUnformatted(o);

    cJSON_Delete(o);
    if (s == NULL)
    {
        return httpd_resp_send_500(req);
    }
    if (status != NULL)
    {
        httpd_resp_set_status(req, status);
    }
    httpd_resp_set_type(req, "application/json");
    esp_err_t r = httpd_resp_send(req, s, HTTPD_RESP_USE_STRLEN);
    free(s);
    return r;
}

static esp_err_t status_handler(httpd_req_t *req)
{
    cJSON *o = cJSON_CreateObject();

    ml_status_json(o);
    return send_json(req, o, NULL);
}

static esp_err_t send_handler(httpd_req_t *req)
{
    char body[ML_BODY_MAX + 1];
    int total = 0;

    if (req->content_len > ML_BODY_MAX)
    {
        return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "body too large");
    }
    while (total < (int)req->content_len)
    {
        int r = httpd_req_recv(req, body + total, req->content_len - total);
        if (r <= 0)
        {
            return httpd_resp_send_err(req, HTTPD_400_BAD_REQUEST, "read error");
        }
        total += r;
    }
    body[total] = '\0';

    cJSON *in = cJSON_Parse(body);
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(in, "to");
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(in, "text");
    const cJSON *ack = cJSON_GetObjectItemCaseSensitive(in, "ack");
    cJSON *o = cJSON_CreateObject();
    uint32_t id = 0;
    esp_err_t err = ESP_ERR_INVALID_ARG;

    if (cJSON_IsString(to) && cJSON_IsString(text))
    {
        err = mesh_link_send(to->valuestring, text->valuestring,
                             cJSON_IsTrue(ack), &id);   /* default off, as
                                                           the action */
    }
    cJSON_Delete(in);

    cJSON_AddBoolToObject(o, "ok", err == ESP_OK);
    if (err == ESP_OK)
    {
        cJSON_AddNumberToObject(o, "id", id);
        return send_json(req, o, NULL);
    }
    cJSON_AddStringToObject(o, "error",
                            err == ESP_ERR_INVALID_STATE
                                ? "no node session (state not ready)"
                                : "need {to: \"!hex\"|decimal|name|\"last\", "
                                  "text}");
    return send_json(req, o, err == ESP_ERR_INVALID_STATE ? "409 Conflict"
                                                          : "400 Bad Request");
}

/* POST /api/mesh/report {to?} -> one telemetry frame now (a test or a
 * manual push) */
static esp_err_t report_handler(httpd_req_t *req)
{
    char body[64] = "";
    int r = (req->content_len > 0 && req->content_len < sizeof(body))
            ? httpd_req_recv(req, body, req->content_len) : 0;
    body[r > 0 ? r : 0] = 0;

    cJSON *in = cJSON_Parse(body);
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(in, "to");
    size_t len = 0;
    uint16_t seq = 0;
    esp_err_t err = ml_report_send(cJSON_IsString(to) ? to->valuestring : NULL,
                                   &len, &seq);
    cJSON_Delete(in);

    cJSON *o = cJSON_CreateObject();
    cJSON_AddBoolToObject(o, "ok", err == ESP_OK);
    cJSON_AddNumberToObject(o, "bytes", (double)len);
    cJSON_AddNumberToObject(o, "seq", seq);
    if (err != ESP_OK)
    {
        cJSON_AddStringToObject(o, "error",
                                err == ESP_ERR_NOT_SUPPORTED ? "no report list set"
                                : err == ESP_ERR_INVALID_ARG ? "no destination"
                                : "no node session");
    }
    return send_json(req, o, err == ESP_OK ? NULL : "409 Conflict");
}

esp_err_t ml_http_register(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/mesh", .method = HTTP_GET, .handler = status_handler },
        { .uri = "/api/mesh/send", .method = HTTP_POST, .handler = send_handler },
        { .uri = "/api/mesh/report", .method = HTTP_POST, .handler = report_handler },
    };

    return http_server_manager_register_handlers(URIS,
                                                 sizeof(URIS) / sizeof(URIS[0]));
}
