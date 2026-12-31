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
 * @file addon_update_fetch.c
 * @brief The fetch path (2026-12-30): the add-on release list with its ETag,
 *        through http_client_manager's streamed GET into a PSRAM buffer of
 *        at most 48 KB, on the component's PSRAM-stack task. The pattern is
 *        fw_update_fetch.c's: https only, a 5xx asked once more, a refused
 *        certificate named.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "http_client_manager.h"

static const char *TAG = ADU_TAG;

#define ADU_LIST_TIMEOUT_MS 15000
#define ADU_LIST_ATTEMPTS   2

typedef struct
{
    char  *buf;
    size_t cap;
    size_t len;
    bool   overflow;
} doc_sink_t;

static bool doc_headers(int status, int64_t content_length, void *ctx)
{
    doc_sink_t *d = ctx;

    (void)status;
    return content_length <= (int64_t)d->cap; /* bigger: not even started */
}

static esp_err_t doc_data(const uint8_t *data, size_t len, void *ctx)
{
    doc_sink_t *d = ctx;

    if (d->len + len > d->cap)
    {
        d->overflow = true;
        return ESP_ERR_INVALID_SIZE;
    }

    memcpy(d->buf + d->len, data, len);
    d->len += len;
    return ESP_OK;
}

static bool is_cert_reason(http_client_fail_reason_t why)
{
    return why == HTTP_CLIENT_FAIL_CERT_EXPIRED ||
           why == HTTP_CLIENT_FAIL_CERT_FUTURE ||
           why == HTTP_CLIENT_FAIL_CERT_NAME ||
           why == HTTP_CLIENT_FAIL_CERT_UNTRUSTED ||
           why == HTTP_CLIENT_FAIL_CERT;
}

const char *adu_transport_code(esp_err_t err, const http_client_stream_info_t *info)
{
    /* a refused certificate is named (a unit whose clock is wrong would read
       "could not be fetched" with nothing to go on); every other failure
       stays the one code */
    http_client_fail_reason_t why = http_client_manager_fail_reason(err, &info->fail);

    return is_cert_reason(why) ? http_client_manager_fail_reason_str(why)
                               : "fetch_failed";
}

esp_err_t adu_fetch_list(const char *url, const char *cert_set,
                         const char *etag, adu_fetch_result_t *out)
{
    char inm[80];
    const char *headers[2] = { "Accept: application/json", inm };
    size_t n_headers = 1;
    doc_sink_t sink = { .cap = ADU_LIST_MAX_BYTES };
    http_client_stream_info_t info = { 0 };
    esp_err_t err = ESP_FAIL;

    memset(out, 0, sizeof(*out));
    out->status = -1;

    if (!adu_url_is_https(url))
    {
        /* the list goes over https and nothing else: a plain http base_url is
           a value a device may have stored, and nothing is asked over it */
        snprintf(out->code, sizeof(out->code), "not_https");
        return ESP_ERR_NOT_ALLOWED;
    }

    if (etag != NULL && etag[0] != '\0')
    {
        snprintf(inm, sizeof(inm), "If-None-Match: %s", etag);
        n_headers = 2;
    }

    sink.buf = heap_caps_malloc(sink.cap + 1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (sink.buf == NULL)
    {
        snprintf(out->code, sizeof(out->code), "no_memory");
        return ESP_ERR_NO_MEM;
    }

    http_client_request_t req =
    {
        .url = url,
        .extra_headers = headers,
        .extra_header_count = n_headers,
        .cert_set = (cert_set != NULL && cert_set[0] != '\0') ? cert_set : NULL,
        .timeout_ms = ADU_LIST_TIMEOUT_MS,
    };
    http_client_stream_cb_t cb = { .on_headers = doc_headers, .on_data = doc_data };

    for (int i = 0; i < ADU_LIST_ATTEMPTS; i++)
    {
        sink.len = 0;
        sink.overflow = false;
        memset(&info, 0, sizeof(info));
        err = http_client_manager_stream(&req, &cb, &sink, &info);

        /* a 5xx is asked once more, like a failed connection:
           raw.githubusercontent.com sometimes answers "503 Backend.max_conn
           reached" and a second request a few seconds later succeeds */
        bool server_busy = err == ESP_OK && info.status_code >= 500 &&
                           info.status_code <= 599;

        if ((err == ESP_OK && !server_busy) ||
            err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_INVALID_SIZE)
        {
            break; /* an answer, or a document too big: no retry helps */
        }

        if (i + 1 < ADU_LIST_ATTEMPTS)
        {
            vTaskDelay(pdMS_TO_TICKS(5000));
        }
    }

    out->status = info.status_code;
    snprintf(out->etag, sizeof(out->etag), "%s", info.etag);

    if (err == ESP_ERR_INVALID_RESPONSE || err == ESP_ERR_INVALID_SIZE ||
        sink.overflow)
    {
        heap_caps_free(sink.buf);
        snprintf(out->code, sizeof(out->code), "too_large");
        return ESP_ERR_INVALID_SIZE;
    }

    if (err != ESP_OK)
    {
        heap_caps_free(sink.buf);
        snprintf(out->code, sizeof(out->code), "%s", adu_transport_code(err, &info));
        return err;
    }

    if (info.status_code == 304)
    {
        heap_caps_free(sink.buf);
        out->etag_hit = true;
        return ESP_OK;
    }

    if (info.status_code < 200 || info.status_code >= 300)
    {
        heap_caps_free(sink.buf);
        snprintf(out->code, sizeof(out->code),
                 (info.status_code == 404) ? "not_found" : "http_%d",
                 info.status_code);
        return ESP_ERR_INVALID_RESPONSE;
    }

    if (!info.complete)
    {
        heap_caps_free(sink.buf);
        snprintf(out->code, sizeof(out->code), "truncated");
        return ESP_ERR_INVALID_SIZE;
    }

    sink.buf[sink.len] = '\0';
    out->body = sink.buf;
    out->len = sink.len;
    ESP_LOGD(TAG, "list %s: %u bytes", url, (unsigned)sink.len);
    return ESP_OK;
}
