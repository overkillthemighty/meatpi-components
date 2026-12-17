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
 *        it stopped, its PSRAM and its CPU duty, and what it offers the
 *        firmware (its statuses, actions, values and settings). Written
 *        without cJSON, one chunk an add-on.
 */
#include "addon_manager_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "http_server_manager.h"

/* one add-on: its 16 values of 47 characters escaped at worst fit; an
   add-on that would not is sent without its hooks ("hooks_omitted") */
#define ADDON_JSON_MAX  (8 * 1024)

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
    put(o, ",\"crashes\":%u,\"emits_dropped\":%u,\"actions_dropped\":%u,"
        "\"uptime_s\":%u", (unsigned)a->crashes, (unsigned)a->emits_dropped,
        (unsigned)a->actions_dropped, (unsigned)a->uptime_s);
}

/* what the add-on offers: its statuses, actions, values and settings */
static void put_hooks(out_t *o, const addon_hooks_view_t *v)
{
    put(o, ",\"statuses\":[");

    for (uint8_t i = 0; i < v->n_status; i++)
    {
        put(o, "%s{\"id\":", i ? "," : "");
        put_str(o, v->status[i].id);
        put(o, ",\"label\":");
        put_str(o, v->status[i].label);
        put(o, ",\"ready\":%s}", v->status_on[i] ? "true" : "false");
    }

    put(o, "],\"actions\":[");

    for (uint8_t i = 0; i < v->n_actions; i++)
    {
        put(o, "%s{\"name\":", i ? "," : "");
        put_str(o, v->action[i]);
        put(o, ",\"label\":");
        put_str(o, v->action_label[i]);
        put(o, ",\"handler\":%s}", v->handler[i] ? "true" : "false");
    }

    put(o, "],\"values\":[");

    for (uint8_t i = 0; i < v->n_values; i++)
    {
        char text[ADDON_VAL_STR_LEN + 16];

        put(o, "%s{\"name\":", i ? "," : "");
        put_str(o, v->value[i].name);
        put(o, ",\"unit\":");
        put_str(o, v->value[i].unit);
        put(o, ",\"value\":");

        if (addon_val_render(&v->val[i], text, sizeof(text)) == ESP_OK)
        {
            put_str(o, text);
        }
        else
        {
            put(o, "null");             /* missing */
        }

        put(o, "}");
    }

    put(o, "],\"settings\":");

    if (v->settings[0] != '\0')
    {
        put_str(o, v->settings);
    }
    else
    {
        put(o, "null");
    }
}

static esp_err_t list_handler(httpd_req_t *req)
{
    addon_info_t *list = heap_caps_calloc(ADDON_MAX, sizeof(addon_info_t),
                                          MALLOC_CAP_SPIRAM);
    addon_hooks_view_t *view = heap_caps_malloc(sizeof(*view),
                                                MALLOC_CAP_SPIRAM);
    out_t o = { heap_caps_malloc(ADDON_JSON_MAX, MALLOC_CAP_SPIRAM),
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
    put(&o, "{\"addons\":[");

    for (size_t i = 0; i < n && err == ESP_OK; i++)
    {
        addon_reg_view((uint8_t)i, view);
        put_addon(&o, &list[i], i == 0);
        put_hooks(&o, view);
        put(&o, "}");

        if (o.len >= o.cap)
        {
            /* past the buffer its JSON would be cut: the add-on without
               what it offers, flagged, so the answer stays whole JSON */
            ESP_LOGW(TAG, "GET /api/addons: %s's hooks left out (over %u "
                     "bytes)", list[i].id, (unsigned)ADDON_JSON_MAX);
            o.len = 0;
            put_addon(&o, &list[i], i == 0);
            put(&o, ",\"hooks_omitted\":true}");
        }

        /* one chunk an add-on */
        err = httpd_resp_send_chunk(req, o.buf, (ssize_t)o.len);
        o.len = 0;
    }

    if (err == ESP_OK)
    {
        put(&o, "],\"max\":%d}", ADDON_MAX);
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
