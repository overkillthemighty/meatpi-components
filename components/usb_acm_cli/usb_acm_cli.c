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
 * @file usb_acm_cli.c
 * @brief CDC-ACM host glue + RX task + the request/response console.
 *
 * CherryUSB calls usbh_cdc_acm_run/stop (usb_acm_cli_cdc.c) when an
 * ACM interface enumerates/detaches. On run: store the instance, assert
 * DTR/RTS, start the RX task. The RX task reads bulk-in into a DMA-safe
 * internal buffer and pushes bytes to a stream buffer (for the
 * request/response path) AND fans chunks to bridge subscribers (raw
 * passthrough) AND, while the GPS switch is on, feeds them to the NMEA
 * reader (a plain GNSS receiver). Writes go bulk-out from a DMA-safe
 * internal buffer (the caller's data may be in PSRAM).
 *
 * Two switches (settings v2, 2026-10-11, issue #978): `gps` (default on)
 * listens: a receiver is read the moment it is plugged in. `console`
 * (default off) talks: the request/response console, the `acm` bridge
 * endpoint and the dongle's 5 s GPS poll. The reader runs while either is
 * on; nothing is ever sent to a device while the console is off.
 *
 * Settings live in usb_acm_cli_settings.c (standard section 4.1); the fix
 * cache and the dongle's poll task in usb_acm_cli_poll.c; the console's
 * request/response and the `acm` bridge endpoint in usb_acm_cli_console.c.
 *
 * The port (2026-12-09): the bound device is a {chip, instance} pair, so a
 * USB-UART bridge (CP210x, usb_acm_cli_cp210x.c) serves everything above
 * exactly like a CDC-ACM device. Only attach and the two bulk transfers
 * know the chip; the per-chip rules are pure (usb_acm_port.c).
 *
 * A claim (usb_acm_cli_claim.c, 2026-12-18) takes the port for one owner,
 * whatever the chip: while it exists every chunk goes to the owner alone
 * (no stream buffer, no bridge subscribers, no NMEA), and the RX task runs
 * whatever the switches say.
 */
#include "usb_acm_cli.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "usbh_core.h"
#include "usbh_cdc_acm.h"

#include "log_manager.h"

#include "esp_timer.h"

#include "usb_acm_cli_private.h"
#include "usb_acm_nmea.h"

static const char *TAG = "usb_acm_cli";

#define ACM_DMA_CHUNK   64      /* CDC-ACM bulk MPS on FS is 64 */
#define ACM_RX_STACK    4096
#define ACM_RX_PRIO     5

/* ---- state ---------------------------------------------------------------- */

static bool s_started;

/* the bound device, published through s_port once its slot is filled.
 * Readers load the pointer once per operation (as they did with the bare
 * CDC-ACM instance). Attaches alternate between two slots, so a slot is
 * rewritten only by the attach AFTER the next one: a reader still holding
 * the previous pointer never sees a half-written {chip, instance}. The
 * store is a release and every load an acquire, so the slot's fields are
 * visible before the pointer is. */
typedef struct
{
    usb_acm_port_kind_t kind;
    void *dev;                  /* struct usbh_cdc_acm * / struct usbh_cp210x * */
    uint16_t vid;
    uint16_t pid;
} acm_port_t;

static acm_port_t s_slots[2] EXT_RAM_BSS_ATTR;
static acm_port_t *s_port;      /* only through port_load / port_publish */
static uint8_t s_slot_next;     /* attach context only (the hub thread) */

static const acm_port_t *port_load(void)
{
    return __atomic_load_n(&s_port, __ATOMIC_ACQUIRE);
}

static void port_publish(acm_port_t *port)
{
    __atomic_store_n(&s_port, port, __ATOMIC_RELEASE);
}

static SemaphoreHandle_t s_tx_lock;
static StaticSemaphore_t s_tx_lock_buf;

/* DMA-capable internal buffers (bulk transfers can't use PSRAM) */
static uint8_t *s_rx_dma;
static uint8_t *s_tx_dma;

static TaskHandle_t s_rx_task;
static StaticTask_t s_rx_tcb;
EXT_RAM_BSS_ATTR static StackType_t s_rx_stack[ACM_RX_STACK];
static volatile bool s_rx_run;
static bool s_rx_made;                  /* under s_reader_mux */
static portMUX_TYPE s_reader_mux = portMUX_INITIALIZER_UNLOCKED; /* internal */

/* a plain GNSS receiver on the console (2026-10-07): it streams NMEA by
 * itself, so the RX task parses the sentences and nothing is ever sent to
 * it (the poll task's `gps -p -j` is the ESPNetLink's console, not NMEA) */
static usb_acm_nmea_t s_nmea EXT_RAM_BSS_ATTR;
static volatile bool s_nmea_mode;

/* the reader runs while either switch is on */
static bool reader_wanted(void)
{
    return usb_acm_cli_settings_gps() || usb_acm_cli_settings_console();
}

/* ---- the chip's bulk transfers -------------------------------------------- */

static int port_in(const acm_port_t *p, uint8_t *buf, uint32_t len,
                   uint32_t timeout_ms)
{
    if (p->kind == USB_ACM_PORT_CP210X)
    {
        return usb_acm_cli_cp210x_in(p->dev, buf, len, timeout_ms);
    }

    return usbh_cdc_acm_bulk_in_transfer((struct usbh_cdc_acm *)p->dev, buf,
                                         len, timeout_ms);
}

static int port_out(const acm_port_t *p, uint8_t *buf, uint32_t len,
                    uint32_t timeout_ms)
{
    if (p->kind == USB_ACM_PORT_CP210X)
    {
        return usb_acm_cli_cp210x_out(p->dev, buf, len, timeout_ms);
    }

    return usbh_cdc_acm_bulk_out_transfer((struct usbh_cdc_acm *)p->dev, buf,
                                          len, timeout_ms);
}

/* ---- write ---------------------------------------------------------------- */

esp_err_t usb_acm_cli_write_raw(const uint8_t *data, size_t len,
                                uint32_t timeout_ms, size_t *sent)
{
    const acm_port_t *port = port_load();
    int64_t until = esp_timer_get_time() / 1000 + (int64_t)timeout_ms;
    esp_err_t err = ESP_OK;

    *sent = 0;

    if (port == NULL || s_tx_dma == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (xSemaphoreTake(s_tx_lock, pdMS_TO_TICKS(timeout_ms)) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT;
    }

    while (*sent < len)
    {
        int64_t left = until - esp_timer_get_time() / 1000;
        size_t chunk = len - *sent;

        if (left <= 0)
        {
            err = ESP_ERR_TIMEOUT;
            break;
        }

        chunk = (chunk > ACM_DMA_CHUNK) ? ACM_DMA_CHUNK : chunk;
        memcpy(s_tx_dma, data + *sent, chunk); /* PSRAM -> internal DMA */

        int r = port_out(port, s_tx_dma, (uint32_t)chunk, (uint32_t)left);

        if (r <= 0)
        {
            err = (r == -USB_ERR_TIMEOUT) ? ESP_ERR_TIMEOUT : ESP_FAIL;
            break;
        }

        *sent += (size_t)r;
    }

    xSemaphoreGive(s_tx_lock);
    return err;
}

/* the console's and the bridge's writes: 3 s a 64-byte chunk, as before */
static esp_err_t acm_write(const uint8_t *data, size_t len)
{
    size_t sent;

    return usb_acm_cli_write_raw(data, len,
                                 3000u * (uint32_t)(len / ACM_DMA_CHUNK + 1),
                                 &sent);
}

/* ---- RX task -------------------------------------------------------------- */

/* a GNSS receiver's sentences straight into the fix cache (an RMC with a
 * fix refreshes it, one without clears it); the first well-formed sentence
 * turns the console into a receiver for as long as it stays attached */
static void feed_nmea(const uint8_t *data, size_t len)
{
    usb_acm_gps_t fix;
    int n = usb_acm_nmea_feed_bytes(&s_nmea, data, len, &fix);

    if (!s_nmea_mode && s_nmea.sentences > 0)
    {
        s_nmea_mode = true;
        usb_acm_cli_events_changed();
        ESP_LOGI(TAG, "NMEA on the console: a GNSS receiver, reading its "
                 "sentences (nothing is sent to it)");
    }

    if (n > 0)
    {
        usb_acm_cli_gps_cache_set(&fix);
        usb_acm_cli_gps_publish(&fix);
    }
    else if (n < 0)
    {
        usb_acm_cli_gps_cache_set(NULL);
    }
}

static void rx_task(void *arg)
{
    (void)arg;

    /* never ends: a stop parks it (a task that deleted itself could
       still be on its static stack when a new one is made there) */
    while (true)
    {
        const acm_port_t *port = port_load();

        if (!s_rx_run || port == NULL || s_rx_dma == NULL)
        {
            vTaskDelay(pdMS_TO_TICKS(100));
            continue;
        }

        int r = port_in(port, s_rx_dma, ACM_DMA_CHUNK,
                        usb_acm_claim_poll_ms());

        /* a claim: the owner alone, its gap measured at arrival */
        if (usb_acm_claim_rx(s_rx_dma, r, esp_timer_get_time() / 1000))
        {
            if (r < 0 && r != -USB_ERR_TIMEOUT)
            {
                vTaskDelay(pdMS_TO_TICKS(50));
            }

            continue;
        }

        if (r > 0)
        {
            /* the console's stream buffer and the bridge subscribers */
            usb_acm_cli_console_feed(s_rx_dma, (size_t)r);

            /* a receiver's position, GPS switch on (a claim's bytes, such as
               a mesh radio's, never reach here) */
            if (usb_acm_cli_settings_gps())
            {
                feed_nmea(s_rx_dma, (size_t)r);
            }
        }
        else if (r < 0 && r != -USB_ERR_TIMEOUT)
        {
            vTaskDelay(pdMS_TO_TICKS(50)); /* transfer error; back off */
        }
    }
}

/* ---- the port: attach/detach from any chip back-end ------------------------- */

void usb_acm_cli_port_attach(usb_acm_port_kind_t kind, void *dev,
                             uint16_t vid, uint16_t pid, uint8_t intf)
{
    /* a device still bound (a second interface, a hub): it is gone for a
     * claim's owner first, so a VID:PID filter never passes the new one as
     * the old, and its IDs are never set while the old is published */
    if (port_load() != NULL)
    {
        port_publish(NULL);
        usb_acm_claim_detached();
    }

    /* alternate slots on every attach, detach or not in between (see the
     * state comment): fill it, then publish it */
    acm_port_t *slot = &s_slots[s_slot_next];

    s_slot_next ^= 1;

    slot->kind = kind;
    slot->dev = dev;
    slot->vid = vid;
    slot->pid = pid;

    /* no xStreamBufferReset here: the RX task may be mid-send (it is the
     * buffer's one writer), usb_acm_cli_command() drains stale bytes
     * reader-side before every request instead */
    usb_acm_nmea_init(&s_nmea);   /* a new device: console until it says NMEA */
    s_nmea_mode = false;
    usb_acm_claim_ids(vid, pid);  /* before it is published: see claim */
    port_publish(slot);
    usb_acm_cli_events_changed();
    usb_acm_claim_attached();

    /* the reader starts with the device while either switch is on or a
     * claim exists */
    bool read = reader_wanted() || usb_acm_claimed();

    if (read)
    {
        (void)usb_acm_cli_reader_ensure();
    }

    ESP_LOGI(TAG, "%s device %04X:%04X attached (intf %u)%s",
             usb_acm_port_word(kind), vid, pid, intf,
             read ? "" : ": not read, both switches are off");
}

void usb_acm_cli_port_detach(void *dev)
{
    const acm_port_t *port = port_load();

    if (port != NULL && port->dev == dev)
    {
        port_publish(NULL);
        usb_acm_cli_events_changed();
        s_nmea_mode = false;
        usb_acm_claim_detached();
        ESP_LOGI(TAG, "%s device detached", usb_acm_port_word(port->kind));
    }
}

/* ---- public API ------------------------------------------------------------ */

bool usb_acm_cli_connected(void)
{
    return port_load() != NULL;
}

bool usb_acm_cli_reading(void)
{
    return port_load() != NULL && s_rx_task != NULL && s_rx_run;
}

bool usb_acm_cli_takes_poll(void)
{
    const acm_port_t *port = port_load();

    return port != NULL &&
           usb_acm_port_takes_poll(port->kind, port->vid, port->pid);
}

const char *usb_acm_cli_port(void)
{
    const acm_port_t *port = port_load();

    return (port != NULL) ? usb_acm_port_word(port->kind) : NULL;
}

bool usb_acm_cli_gps_enabled(void)
{
    return usb_acm_cli_settings_gps();
}

bool usb_acm_cli_console_enabled(void)
{
    return usb_acm_cli_settings_console();
}

const char *usb_acm_cli_mode(void)
{
    return s_nmea_mode ? "nmea" : "console";
}

uint32_t usb_acm_cli_nmea_sentences(void)
{
    return s_nmea.sentences;
}

esp_err_t usb_acm_cli_tx(const uint8_t *data, size_t len)
{
    return (s_tx_lock != NULL) ? acm_write(data, len) : ESP_ERR_INVALID_STATE;
}

/* ---- the reader, for the switches and for a claim ---------------------------- */

/* DMA-capable internal buffers for the bulk transfers (64 B each): made
   once, by start() when a switch wants the reader, or by the first claim */
static esp_err_t dma_ensure(void)
{
    uint8_t *rx = s_rx_dma ? NULL : heap_caps_malloc(ACM_DMA_CHUNK,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA);
    uint8_t *tx = s_tx_dma ? NULL : heap_caps_malloc(ACM_DMA_CHUNK,
                                                     MALLOC_CAP_INTERNAL |
                                                     MALLOC_CAP_DMA);

    portENTER_CRITICAL(&s_reader_mux);

    if (s_rx_dma == NULL)
    {
        s_rx_dma = rx;
        rx = NULL;
    }

    if (s_tx_dma == NULL)
    {
        s_tx_dma = tx;
        tx = NULL;
    }

    portEXIT_CRITICAL(&s_reader_mux);
    heap_caps_free(rx);                 /* another caller was first */
    heap_caps_free(tx);
    return (s_rx_dma != NULL && s_tx_dma != NULL) ? ESP_OK : ESP_ERR_NO_MEM;
}

esp_err_t usb_acm_cli_reader_ensure(void)
{
    bool create = false;

    if (dma_ensure() != ESP_OK)
    {
        return ESP_ERR_NO_MEM;
    }

    /* one task: the USB host's task (attach) and a claimer may both ask */
    portENTER_CRITICAL(&s_reader_mux);

    if (!s_rx_made)
    {
        s_rx_made = true;               /* one creator, ever */
        create = true;
    }

    s_rx_run = true;                    /* a parked reader goes on */

    portEXIT_CRITICAL(&s_reader_mux);

    if (create)
    {
        s_rx_task = xTaskCreateStatic(rx_task, "usb_acm_rx", ACM_RX_STACK,
                                      NULL, ACM_RX_PRIO, s_rx_stack,
                                      &s_rx_tcb);
    }

    return ESP_OK;
}

void usb_acm_cli_reader_settle(void)
{
    /* under the mux, as ensure: a claim sets its flag before its ensure, so
       this sees the claim or the ensure comes after it (review 2026-12-17) */
    portENTER_CRITICAL(&s_reader_mux);
    s_rx_run = s_rx_run && (reader_wanted() || usb_acm_claimed()); /* park */
    portEXIT_CRITICAL(&s_reader_mux);
}

/* the claim's line(): the bound chip's line coding, then DTR and RTS in one
   request (no half state for an auto-reset circuit) */
esp_err_t usb_acm_cli_port_line(struct cdc_line_coding *lc, bool dtr, bool rts)
{
    const acm_port_t *p = port_load();

    if (p == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (p->kind == USB_ACM_PORT_CP210X)
    {
        return usb_acm_cli_cp210x_line(p->dev, lc, dtr, rts);
    }

    struct usbh_cdc_acm *acm = (struct usbh_cdc_acm *)p->dev;

    if (usbh_cdc_acm_set_line_coding(acm, lc) < 0)
    {
        return ESP_FAIL;
    }

    return (usbh_cdc_acm_set_line_state(acm, dtr, rts) < 0) ? ESP_FAIL : ESP_OK;
}

bool usb_acm_cli_started(void)
{
    return s_started;
}

/* ---- lifecycle -------------------------------------------------------------- */

esp_err_t usb_acm_cli_init(void)
{
    static const log_descriptor_t LOG_DESC = { "usb_acm_cli", ESP_LOG_INFO };

    log_manager_register(&LOG_DESC);

    usb_acm_cli_cdc_link(); /* keeps the CDC-ACM callbacks in the link */
    s_tx_lock = xSemaphoreCreateMutexStatic(&s_tx_lock_buf);
    usb_acm_cli_console_init();
    usb_acm_claim_init();
    (void)usb_acm_cli_poll_init();
    usb_acm_cli_events_register();

    return usb_acm_cli_settings_register();
}

esp_err_t usb_acm_cli_start(void)
{
    if (!usb_acm_cli_settings_is_configured())
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (s_started)
    {
        return ESP_OK;
    }

    s_started = true;

    /* 2026-12-30: a claim wants the reader as much as a switch does: after
       a stop and a start with both switches off it got no bytes */
    if (!reader_wanted() && !usb_acm_claimed())
    {
        ESP_LOGI(TAG, "disabled by settings (gps off, console off)");
        return ESP_OK;
    }

    if (dma_ensure() != ESP_OK)
    {
        ESP_LOGE(TAG, "DMA buffer alloc failed");
        return ESP_ERR_NO_MEM;
    }

    if (usb_acm_claimed())
    {
        (void)usb_acm_cli_reader_ensure();
    }

    if (usb_acm_cli_settings_console())
    {
        usb_acm_cli_console_endpoint(); /* raw passthrough (like obd) */
        (void)usb_acm_cli_poll_start();
    }

    ESP_LOGI(TAG, "started (gps receiver %s, ESPNetLink console %s)",
             usb_acm_cli_settings_gps() ? "on" : "off",
             usb_acm_cli_settings_console() ? "on: endpoint 'acm', GPS poll"
                                            : "off");
    return ESP_OK;
}

esp_err_t usb_acm_cli_stop(void)
{
    s_rx_run = false;
    usb_acm_cli_poll_stop();
    s_started = false;
    return ESP_OK;
}
