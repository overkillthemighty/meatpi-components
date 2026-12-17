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
 * @file usb_acm_cli_console.c
 * @brief The ESPNetLink console's request/response and the `acm` bridge
 *        endpoint (moved out of usb_acm_cli.c 2026-12-17 to keep that
 *        file within the 700-line limit). The RX task hands every chunk
 *        here (usb_acm_cli_console_feed): into the stream buffer the
 *        command path reads, and to the bridge subscribers. Writes go
 *        through the port's TX lock (usb_acm_cli_tx).
 */
#include "usb_acm_cli.h"

#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"

#include "bridge_manager.h"

#include "usb_acm_cli_private.h"

#define ACM_RX_SB_SIZE  2048
#define ACM_MAX_SUBS    2

/* Request/response termination: the ESPNetLink console ends every
 * response with its prompt, that is the END marker. Quiet time is
 * only a FALLBACK for prompt-less output, and it must be LAZY: the
 * modem legs go silent mid-response (`lte -j` pauses >700 ms between
 * "iccid": and the value while it runs the AT query), not just
 * between echo and payload. The original 150 ms quiet-settle raced
 * even `ver`'s echo→body gap: the web-UI "no reply" bug. */
#define ACM_PROMPT            "esp>"
#define ACM_QUIET_FALLBACK_MS 2000

static StreamBufferHandle_t s_rx_sb;
static StaticStreamBuffer_t s_rx_sb_buf;
/* StreamBuffer storage in PSRAM; the control block stays internal */
static uint8_t s_rx_sb_store[ACM_RX_SB_SIZE + 1] EXT_RAM_BSS_ATTR;

static SemaphoreHandle_t s_cmd_lock;
static StaticSemaphore_t s_cmd_lock_buf;

/* bridge subscribers (raw passthrough) */
static QueueHandle_t s_subs[ACM_MAX_SUBS];
static SemaphoreHandle_t s_subs_lock;
static StaticSemaphore_t s_subs_lock_buf;

static void fan_to_subs(const uint8_t *data, size_t len)
{
    xSemaphoreTake(s_subs_lock, portMAX_DELAY);

    for (int i = 0; i < ACM_MAX_SUBS; i++)
    {
        if (s_subs[i] == NULL)
        {
            continue;
        }

        size_t off = 0;

        while (off < len)
        {
            bridge_chunk_t c;
            size_t take = len - off;

            if (take > sizeof(c.data))
            {
                take = sizeof(c.data);
            }

            c.len = (uint16_t)take;
            memcpy(c.data, data + off, take);
            off += take;
            (void)xQueueSend(s_subs[i], &c, 0); /* drop on full */
        }
    }

    xSemaphoreGive(s_subs_lock);
}

void usb_acm_cli_console_feed(const uint8_t *data, size_t len)
{
    /* request/response path: bounded stream buffer */
    (void)xStreamBufferSend(s_rx_sb, data, len, 0);
    /* passthrough path: fan to bridge subscribers */
    fan_to_subs(data, len);
}

/* ---- the console's request/response ----------------------------------------- */

esp_err_t usb_acm_cli_command(const char *line, char *resp, size_t resp_cap,
                              size_t *resp_len, uint32_t timeout_ms)
{
    if (line == NULL || resp == NULL || resp_len == NULL || resp_cap == 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!usb_acm_cli_settings_console())
    {
        return ESP_ERR_NOT_SUPPORTED; /* the console is off: nothing is sent */
    }

    if (!usb_acm_cli_connected())
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (xSemaphoreTake(s_cmd_lock, pdMS_TO_TICKS(200)) != pdTRUE)
    {
        return ESP_ERR_INVALID_STATE; /* busy */
    }

    /* Flush stale RX by DRAINING, never xStreamBufferReset: the RX task
     * is a concurrent WRITER, and reset is not safe against an in-flight
     * send (stream buffers support exactly one reader + one writer, and
     * this command path is the one reader). resp doubles as scratch. */
    while (xStreamBufferReceive(s_rx_sb, resp, resp_cap - 1, 0) > 0)
    {
        /* discard */
    }

    size_t n = strlen(line);
    esp_err_t err = usb_acm_cli_tx((const uint8_t *)line, n);

    if (err == ESP_OK && (n == 0 || line[n - 1] != '\r'))
    {
        err = usb_acm_cli_tx((const uint8_t *)"\r", 1);
    }

    if (err != ESP_OK)
    {
        xSemaphoreGive(s_cmd_lock);
        return err;
    }

    size_t got = 0;
    uint32_t waited = 0;
    uint32_t quiet = 0;

    while (waited < timeout_ms && got + 1 < resp_cap)
    {
        size_t r = xStreamBufferReceive(s_rx_sb, resp + got,
                                        resp_cap - 1 - got,
                                        pdMS_TO_TICKS(50));
        waited += 50;

        if (r > 0)
        {
            got += r;
            quiet = 0;

            /* trailing whitespace then the prompt = response complete */
            size_t end = got;

            while (end > 0 && (resp[end - 1] == '\r' ||
                               resp[end - 1] == '\n' ||
                               resp[end - 1] == ' '))
            {
                end--;
            }

            const size_t pn = sizeof(ACM_PROMPT) - 1;

            if (end >= pn &&
                memcmp(resp + end - pn, ACM_PROMPT, pn) == 0)
            {
                break;
            }
        }
        else
        {
            quiet += 50;

            if (got > 0 && quiet >= ACM_QUIET_FALLBACK_MS)
            {
                break; /* prompt-less output settled */
            }
        }
    }

    resp[got] = '\0';
    *resp_len = got;
    xSemaphoreGive(s_cmd_lock);
    return ESP_OK;
}

/* ---- bridge endpoint (raw passthrough) ------------------------------------- */

static esp_err_t ep_send(const uint8_t *data, size_t len)
{
    /* a claim's port: no TCP client talks to its device */
    if (!usb_acm_cli_connected() || usb_acm_claimed())
    {
        return ESP_ERR_INVALID_STATE;
    }

    return usb_acm_cli_tx(data, len);
}

static esp_err_t ep_subscribe(QueueHandle_t q)
{
    esp_err_t err = ESP_ERR_NO_MEM;

    if (usb_acm_claimed())
    {
        return ESP_ERR_INVALID_STATE;   /* the claim's bytes are its own */
    }

    xSemaphoreTake(s_subs_lock, portMAX_DELAY);

    for (int i = 0; i < ACM_MAX_SUBS; i++)
    {
        if (s_subs[i] == NULL)
        {
            s_subs[i] = q;
            err = ESP_OK;
            break;
        }
    }

    xSemaphoreGive(s_subs_lock);
    return err;
}

static esp_err_t ep_unsubscribe(QueueHandle_t q)
{
    xSemaphoreTake(s_subs_lock, portMAX_DELAY);

    for (int i = 0; i < ACM_MAX_SUBS; i++)
    {
        if (s_subs[i] == q)
        {
            s_subs[i] = NULL;
        }
    }

    xSemaphoreGive(s_subs_lock);
    return ESP_OK;
}

/* the subscriber slots, for the public tap (usb_acm_cli_tap.c) */
esp_err_t usb_acm_cli_sub(void *queue, bool add)
{
    if (s_subs_lock == NULL || queue == NULL)
    {
        return ESP_ERR_INVALID_STATE;        /* before init */
    }
    return add ? ep_subscribe((QueueHandle_t)queue)
               : ep_unsubscribe((QueueHandle_t)queue);
}

void usb_acm_cli_console_endpoint(void)
{
    static const bridge_endpoint_t EP =
    {
        .name = "acm", .send = ep_send,
        .subscribe = ep_subscribe, .unsubscribe = ep_unsubscribe,
    };

    (void)bridge_manager_register_endpoint(&EP);
}

void usb_acm_cli_console_init(void)
{
    s_rx_sb = xStreamBufferCreateStatic(ACM_RX_SB_SIZE, 1, s_rx_sb_store,
                                        &s_rx_sb_buf);
    s_cmd_lock = xSemaphoreCreateMutexStatic(&s_cmd_lock_buf);
    s_subs_lock = xSemaphoreCreateMutexStatic(&s_subs_lock_buf);
}
