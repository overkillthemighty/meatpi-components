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
 * @file tx_log_http.c
 * @brief GET /api/txlog (the ring as text/plain, chunked; ?since=<uptime_ms>)
 *        and DELETE /api/txlog (hide the ring's lines; the SD files stay).
 *        The pattern of GET /api/logs/ring. 2026-12-07, private build.
 */
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "http_server_manager.h"

#include "tx_log.h"
#include "tx_log_core.h"

#define TXL_HTTP_CHUNK 1024

/* the snapshot chunk and its filtered copy: PSRAM (§9.4 serving rules) */
static char s_in[TXL_HTTP_CHUNK] EXT_RAM_BSS_ATTR;
static char s_out[TXL_HTTP_CHUNK] EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */

static uint32_t since_from_query(httpd_req_t *req)
{
    char query[48];
    char val[16];

    if (httpd_req_get_url_query_str(req, query, sizeof(query)) != ESP_OK ||
        httpd_query_key_value(query, "since", val, sizeof(val)) != ESP_OK)
    {
        return 0;
    }

    return (uint32_t)strtoul(val, NULL, 10);
}

static esp_err_t txlog_get_handler(httpd_req_t *req)
{
    uint32_t since = since_from_query(req);
    uint64_t cursor = 0;
    esp_err_t err = ESP_OK;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(3000)) != pdTRUE)
    {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "tx log busy");
    }

    httpd_resp_set_type(req, "text/plain");

    while (err == ESP_OK)
    {
        size_t n = tx_log_read(s_in, sizeof(s_in), &cursor);

        if (n == 0)
        {
            break;
        }

        n = txl_filter_since(s_in, n, since, s_out);

        if (n > 0)
        {
            err = httpd_resp_send_chunk(req, s_out, (ssize_t)n);
        }
    }

    if (err == ESP_OK)
    {
        err = httpd_resp_send_chunk(req, NULL, 0); /* end of stream */
    }

    xSemaphoreGive(s_lock);
    return err;
}

static esp_err_t txlog_delete_handler(httpd_req_t *req)
{
    tx_log_clear();
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_sendstr(req, "{\"ok\":true}");
}

esp_err_t tx_log_register_http(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/txlog", .method = HTTP_GET,
          .handler = txlog_get_handler },
        { .uri = "/api/txlog", .method = HTTP_DELETE,
          .handler = txlog_delete_handler },
    };

    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    return http_server_manager_register_handlers(
        URIS, sizeof(URIS) / sizeof(URIS[0]));
}
