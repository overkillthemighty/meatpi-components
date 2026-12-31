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
 * @file addon_update_download.c
 * @brief The package download of an install job (2026-12-30), on the
 *        component's task: a GET through http_client_manager's stream into a
 *        PSRAM buffer of exactly the listed size, with the SHA-256 computed
 *        as the bytes arrive (PSA: mbedtls 4.1 has no mbedtls_sha256 API).
 *        Content-Length must equal the size, one byte more stops the stream,
 *        three attempts for a transport failure or a 5xx, and an abort or the
 *        sleep stop ends it between two chunks.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "psa/crypto.h"

static const char *TAG = ADU_TAG;

typedef struct
{
    uint8_t *buf;
    uint32_t size;
    uint32_t received;
    psa_hash_operation_t hash;
    bool     hash_open;
    int      bad_status;     /**< a non-2xx final status, 0 none                  */
    bool     bad_length;     /**< Content-Length is not the size                  */
    int64_t  length;
    bool     overflow;       /**< more than the listed size arrived               */
    bool     aborted;
    bool     hash_failed;
} dl_sink_t;

static bool stop_wanted(void)
{
    return ADU->abort || ADU->stopped;
}

static bool dl_headers(int status, int64_t content_length, void *ctx)
{
    dl_sink_t *d = ctx;

    if (status < 200 || status > 299)
    {
        d->bad_status = status;
        return false;
    }

    if (!adu_length_ok(content_length, d->size))
    {
        d->bad_length = true;
        d->length = content_length;
        return false;
    }

    return true;
}

static esp_err_t dl_data(const uint8_t *data, size_t len, void *ctx)
{
    dl_sink_t *d = ctx;

    if (stop_wanted())
    {
        d->aborted = true;
        return ESP_ERR_INVALID_STATE;
    }

    if ((uint64_t)d->received + len > d->size)
    {
        d->overflow = true;         /* size + 1 bytes: stop, nothing more is read */
        return ESP_ERR_INVALID_SIZE;
    }

    if (!d->hash_open || psa_hash_update(&d->hash, data, len) != PSA_SUCCESS)
    {
        d->hash_failed = true;
        return ESP_FAIL;
    }

    memcpy(d->buf + d->received, data, len);
    d->received += (uint32_t)len;

    adu_lock();
    ADU->job.received = d->received;
    adu_unlock();
    adu_renew_hold();
    return ESP_OK;
}

static void dl_hash_begin(dl_sink_t *d)
{
    if (d->hash_open)
    {
        psa_hash_abort(&d->hash);
    }

    d->hash = psa_hash_operation_init();
    d->hash_open = psa_hash_setup(&d->hash, PSA_ALG_SHA_256) == PSA_SUCCESS;
    d->received = 0;
    d->bad_status = 0;
    d->bad_length = false;
    d->overflow = false;
    d->hash_failed = false;
}

/** One attempt's verdict: the code ("" fine) and a sentence for the detail. */
static void dl_verdict(const dl_sink_t *d, esp_err_t err,
                       const http_client_stream_info_t *info, adu_dl_result_t *out)
{
    out->code[0] = '\0';
    out->detail[0] = '\0';

    if (d->aborted)
    {
        snprintf(out->code, sizeof(out->code), "aborted");
    }
    else if (d->hash_failed || !d->hash_open)
    {
        snprintf(out->code, sizeof(out->code), "sha256_unavailable");
        snprintf(out->detail, sizeof(out->detail), "the device could not start a SHA-256");
    }
    else if (d->bad_status != 0)
    {
        snprintf(out->code, sizeof(out->code), "http_%d", d->bad_status);
    }
    else if (d->bad_length)
    {
        snprintf(out->code, sizeof(out->code), "size_mismatch");
        adu_length_detail(d->length, d->size, out->detail, sizeof(out->detail));
    }
    else if (d->overflow)
    {
        snprintf(out->code, sizeof(out->code), "size_mismatch");
        snprintf(out->detail, sizeof(out->detail),
                 "more data than the %lu bytes the release list says",
                 (unsigned long)d->size);
    }
    else if (err != ESP_OK)
    {
        snprintf(out->code, sizeof(out->code), "%s", adu_transport_code(err, info));
    }
    else if (!info->complete || d->received != d->size)
    {
        snprintf(out->code, sizeof(out->code), "fetch_failed");
        snprintf(out->detail, sizeof(out->detail), "the download ended after %lu of %lu bytes",
                 (unsigned long)d->received, (unsigned long)d->size);
    }
}

/** Wait between attempts in slices, so an abort is not kept waiting. */
static bool retry_pause(void)
{
    for (int waited = 0; waited < ADU_DL_RETRY_MS; waited += 100)
    {
        if (stop_wanted())
        {
            return false;
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }

    return true;
}

esp_err_t adu_download(const char *url, const char *cert_set, uint8_t *buf,
                       uint32_t size, adu_dl_result_t *out)
{
    static const char *const HEADERS[1] = { "Accept: application/octet-stream" };
    dl_sink_t d = { .buf = buf, .size = size };
    http_client_request_t req =
    {
        .url = url,
        .extra_headers = HEADERS,
        .extra_header_count = 1,
        .cert_set = (cert_set != NULL && cert_set[0] != '\0') ? cert_set : NULL,
        .timeout_ms = ADU_DL_TIMEOUT_MS,
    };
    http_client_stream_cb_t cb = { .on_headers = dl_headers, .on_data = dl_data };

    memset(out, 0, sizeof(*out));

    if (!adu_url_is_https(url))
    {
        snprintf(out->code, sizeof(out->code), "not_https");
        return ESP_ERR_NOT_ALLOWED;
    }

    for (int attempt = 1; attempt <= ADU_DL_ATTEMPTS; attempt++)
    {
        http_client_stream_info_t info;
        esp_err_t err;

        adu_lock();
        ADU->job.attempt = (uint8_t)attempt;
        ADU->job.received = 0;
        adu_unlock();

        dl_hash_begin(&d);
        memset(&info, 0, sizeof(info));
        err = http_client_manager_stream(&req, &cb, &d, &info);
        dl_verdict(&d, err, &info, out);

        if (out->code[0] == '\0')
        {
            size_t olen = 0;

            if (psa_hash_finish(&d.hash, out->digest, sizeof(out->digest), &olen) !=
                    PSA_SUCCESS || olen != sizeof(out->digest))
            {
                snprintf(out->code, sizeof(out->code), "sha256_unavailable");
            }

            d.hash_open = false;
            out->received = d.received;
            break;
        }

        out->received = d.received;
        ESP_LOGW(TAG, "package download, attempt %d of %d: %s (status %d)", attempt,
                 ADU_DL_ATTEMPTS, out->code, info.status_code);

        /* 2026-12-30: an abort in the pause is `aborted`, not the last
           attempt's transport code */
        adu_attempt_next_t next = adu_attempt_next(out->code, attempt, ADU_DL_ATTEMPTS,
                                                   stop_wanted());

        if (next == ADU_ATTEMPT_RETRY && !retry_pause())
        {
            next = ADU_ATTEMPT_ABORT;
        }

        if (next == ADU_ATTEMPT_ABORT)
        {
            snprintf(out->code, sizeof(out->code), "aborted");
            out->detail[0] = '\0';
        }

        if (next != ADU_ATTEMPT_RETRY)
        {
            break;
        }
    }

    if (d.hash_open)
    {
        psa_hash_abort(&d.hash);
    }

    return (out->code[0] == '\0') ? ESP_OK : ESP_FAIL;
}
