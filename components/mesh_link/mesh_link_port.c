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
 * @file mesh_link_port.c
 * @brief The node's USB serial port (2026-12-17): usb_acm_cli's serial
 *        claim, held from mesh_link_start to mesh_link_stop, for any
 *        device (VID:PID 0:0) and without gap marking (the task finds the
 *        frame boundaries itself, as it did over the raw tap before).
 *
 * The claim's rx runs on usb_acm_cli's RX task under the claim's lock, so
 * it only queues the bytes, in chunks, and never blocks; the mesh_link task
 * reads the queue. While the claim is held nobody else reads the port: the
 * NMEA reader is paused, the `acm` bridge and the console get nothing, and
 * an add-on's serial.open() answers owned:mesh_link.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#include "usb_acm_cli.h"

#include "mesh_link_private.h"

static const char *TAG = "mesh_link";

#define ML_OWNER    "mesh_link"     /* the claim's owner name              */
#define ML_RXQ_LEN  24
/* a frame's write: 3 s a 64-byte chunk, what the raw tap's write gave it */
#define ML_TX_MS(n) (3000u * (uint32_t)((n) / 64u + 1u))

static QueueHandle_t s_rxq;
static StaticQueue_t s_rxq_buf;
static uint8_t s_rxq_store[ML_RXQ_LEN * sizeof(ml_chunk_t)] EXT_RAM_BSS_ATTR;

/* usb_acm_cli's RX task: never blocks. A full queue takes no more; the rest
   is dropped, and the task's full-queue check resyncs the stream */
static size_t on_rx(const uint8_t *data, size_t len, bool gap, uint32_t dropped,
                    int64_t t_ms, void *ctx)
{
    ml_chunk_t ch;
    size_t off = 0;

    (void)gap;
    (void)dropped;
    (void)t_ms;
    (void)ctx;

    while (off < len)
    {
        ch.len = (uint16_t)((len - off < sizeof(ch.data)) ? len - off
                                                          : sizeof(ch.data));
        memcpy(ch.data, data + off, ch.len);

        if (xQueueSend(s_rxq, &ch, 0) != pdTRUE)
        {
            break;
        }

        off += ch.len;
    }

    return off;
}

void ml_port_init(void)
{
    s_rxq = xQueueCreateStatic(ML_RXQ_LEN, sizeof(ml_chunk_t), s_rxq_store,
                               &s_rxq_buf);
}

esp_err_t ml_port_claim(void)
{
    static const usb_acm_owner_t OPS = { .rx = on_rx };
    char who[USB_ACM_OWNER_LEN];
    esp_err_t err = usb_acm_cli_claim(ML_OWNER, &OPS, NULL, 0, 0, 0);

    if (err == ESP_OK)
    {
        return ESP_OK;
    }

    if (usb_acm_cli_claimed_by(who, sizeof(who)))
    {
        ESP_LOGE(TAG, "the USB serial port is %s's: no node session", who);
    }
    else if (err == ESP_ERR_NOT_SUPPORTED)
    {
        ESP_LOGE(TAG, "the USB serial port is the ESPNetLink console's "
                 "(usb_acm_cli console on): no node session");
    }
    else
    {
        ESP_LOGE(TAG, "no claim on the USB serial port (%s)",
                 esp_err_to_name(err));
    }

    return err;
}

void ml_port_release(void)
{
    /* a barrier: on_rx is never called again once it returns */
    (void)usb_acm_cli_release(ML_OWNER);
}

esp_err_t ml_port_write(const uint8_t *data, size_t len)
{
    return usb_acm_cli_write(ML_OWNER, data, len, ML_TX_MS(len), NULL);
}

bool ml_port_full(void)
{
    return uxQueueMessagesWaiting(s_rxq) >= ML_RXQ_LEN;
}

bool ml_port_recv(ml_chunk_t *c, uint32_t wait_ms)
{
    return xQueueReceive(s_rxq, c, pdMS_TO_TICKS(wait_ms)) == pdTRUE;
}
