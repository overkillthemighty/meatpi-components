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
 * @brief GET /api/addons: every add-on the engine found, its state, why
 *        it stopped, its PSRAM and its CPU duty. Written without cJSON.
 */
#include "addon_manager_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "http_server_manager.h"

#define ADDON_JSON_MAX  (ADDON_MAX * 400 + 64)

static const char *TAG = "addon_manager";

typedef struct
{
    char  *buf;
    size_t cap;
    size_t len;
} out_t;

static void put(out_t *o, const char *fmt, ...)
{
    va_list ap;

    if (o->len >= o->cap)
    {
        return;
    }

    va_start(ap, fmt);

    int w = vsnprintf(o->buf + o->len, o->cap - o->len, fmt, ap);

    va_end(ap);
    o->len = (w < 0) ? o->cap : o->len + (size_t)w;
}

/* a JSON string: quotes, backslashes and control characters escaped */
static void put_str(out_t *o, const char *s)
{
    put(o, "\"");

    for (; s != NULL && *s != '\0'; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\')
        {
            put(o, "\\%c", c);
        }
        else if (c < 0x20)
        {
            put(o, "\\u%04x", c);
        }
        else
        {
            put(o, "%c", c);
        }
    }

    put(o, "\"");
}

static void put_addon(out_t *o, const addon_info_t *a, bool first)
{
    put(o, "%s{\"id\":", first ? "" : ",");
    put_str(o, a->id);
    put(o, ",\"version\":");
    put_str(o, a->version);
    put(o, ",\"state\":\"%s\",\"reason\":\"%s\",\"detail\":",
        addon_state_name(a->state), addon_reason_name(a->reason));
    put_str(o, a->detail);
    put(o, ",\"psram\":{\"used\":%u,\"peak\":%u,\"cap\":%u}",
        (unsigned)a->psram_used, (unsigned)a->psram_peak,
        (unsigned)a->psram_cap);
    put(o, ",\"cpu\":{\"class\":\"%s\",\"permille\":%u}",
        addon_cpu_class_name(a->cpu), (unsigned)a->cpu_permille);
    put(o, ",\"crashes\":%u,\"emits_dropped\":%u,\"uptime_s\":%u}",
        (unsigned)a->crashes, (unsigned)a->emits_dropped,
        (unsigned)a->uptime_s);
}

static esp_err_t list_handler(httpd_req_t *req)
{
    addon_info_t *list = heap_caps_calloc(ADDON_MAX, sizeof(addon_info_t),
                                          MALLOC_CAP_SPIRAM);
    out_t o = { heap_caps_malloc(ADDON_JSON_MAX, MALLOC_CAP_SPIRAM),
                ADDON_JSON_MAX, 0 };

    if (list == NULL || o.buf == NULL)
    {
        heap_caps_free(list);
        heap_caps_free(o.buf);
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "oom");
    }

    size_t n = addon_manager_list(list, ADDON_MAX);

    put(&o, "{\"addons\":[");

    for (size_t i = 0; i < n; i++)
    {
        put_addon(&o, &list[i], i == 0);
    }

    put(&o, "],\"max\":%d}", ADDON_MAX);

    esp_err_t err;

    if (o.len >= o.cap)
    {
        err = httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                  "the list does not fit");
    }
    else
    {
        httpd_resp_set_type(req, "application/json");
        err = httpd_resp_send(req, o.buf, (ssize_t)o.len);
    }

    heap_caps_free(list);
    heap_caps_free(o.buf);
    return err;
}

esp_err_t addon_http_register(void)
{
    static const httpd_uri_t URI =
    {
        .uri = "/api/addons", .method = HTTP_GET, .handler = list_handler,
    };

    esp_err_t err = http_server_manager_register_uri(&URI);

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "GET /api/addons not registered: %s",
                 esp_err_to_name(err));
    }

    return err;
}
