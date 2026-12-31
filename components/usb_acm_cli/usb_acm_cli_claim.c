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
 * @file usb_acm_cli_claim.c
 * @brief The serial claim (2026-12-18): one owner at a time takes the
 *        USB serial port. The RX task hands it every byte with the gap and
 *        drop measures of usb_acm_claim_core.c; the owner writes, sets the
 *        line, and hears of a device going and coming. The lock is a
 *        mutex the RX task holds only around one call of the owner's rx
 *        (which never blocks), so a release is a barrier: once it
 *        returns, the owner's callbacks are never called again.
 */
#include "usb_acm_cli.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "usbh_core.h"
#include "usbh_cdc_acm.h"

#include "usb_acm_claim_core.h"
#include "usb_acm_cli_private.h"

static const char *TAG = "usb_acm_cli";

#define ACM_BAUD_MIN 300
#define ACM_BAUD_MAX 4000000

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;            /* internal: FreeRTOS object */

/* under s_lock */
static char s_owner[USB_ACM_OWNER_LEN];
static usb_acm_owner_t s_ops;
static void *s_ctx;
static usb_acm_gap_t s_gap;
static volatile bool s_claimed;                 /* also read without it */
static uint32_t s_writing;                      /* owner writes in flight */

/* under s_lock (2026-12-30): the VID:PID the claim asked for, 0:0 = any */
static uint16_t s_want_vid;
static uint16_t s_want_pid;

static volatile uint16_t s_vid;
static volatile uint16_t s_pid;
static volatile uint32_t s_attaches;

static int64_t now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

/* under s_lock, given back while it waits: until no owner write is in
   flight, so a release is a barrier for writes too (review 2026-12-17) */
static void writes_drain(void)
{
    while (s_writing > 0)
    {
        xSemaphoreGive(s_lock);
        vTaskDelay(pdMS_TO_TICKS(5));
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }
}

void usb_acm_claim_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

bool usb_acm_claimed(void)
{
    return s_claimed;
}

static bool owner_ok(const char *owner)
{
    size_t n = (owner != NULL) ? strlen(owner) : 0;

    return n >= 1 && n < USB_ACM_OWNER_LEN;
}

/* under s_lock: @p owner holds the port */
static bool holds(const char *owner)
{
    return s_claimed && owner != NULL && strcmp(s_owner, owner) == 0;
}

/* under s_lock (2026-12-30): the ids of the device last bound are the ones
   the claim asked for (0:0: any). The ids are those of a device that is
   there, or of one that has just gone (a detach), as in claim() */
static bool ids_match(void)
{
    return usb_acm_ids_ok(true, s_vid, s_pid, s_want_vid, s_want_pid);
}

/* under s_lock: the device bound now is one the owner may talk to. A claim
   for a VID:PID is not carried over to another device plugged in later */
static bool bound_ok(void)
{
    return usb_acm_ids_ok(usb_acm_cli_connected(), s_vid, s_pid, s_want_vid,
                          s_want_pid);
}

esp_err_t usb_acm_cli_claim(const char *owner, const usb_acm_owner_t *ops,
                            void *ctx, uint32_t idle_ms, uint16_t vid,
                            uint16_t pid)
{
    if (!owner_ok(owner) || ops == NULL || ops->rx == NULL ||
        idle_ms > USB_ACM_IDLE_MAX_MS)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_lock == NULL || !usb_acm_cli_started())
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* the ESPNetLink's console: the port is not to be taken from it */
    if (usb_acm_cli_console_enabled())
    {
        return ESP_ERR_NOT_SUPPORTED;
    }

    esp_err_t err = usb_acm_cli_reader_ensure();

    if (err != ESP_OK)
    {
        return err;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    writes_drain();                     /* a release still draining */

    /* the IDs are set under this lock before the device is published, and
       a device gone is unpublished before its detach takes the lock */
    if (s_claimed ||
        !usb_acm_ids_ok(usb_acm_cli_connected(), s_vid, s_pid, vid, pid))
    {
        err = (s_claimed || !usb_acm_cli_connected()) ? ESP_ERR_INVALID_STATE
                                                      : ESP_ERR_NOT_FOUND;
        xSemaphoreGive(s_lock);
        usb_acm_cli_reader_settle();    /* refused: off again if unwanted */
        return err;
    }

    snprintf(s_owner, sizeof(s_owner), "%s", owner);
    s_ops = *ops;
    s_ctx = ctx;
    s_want_vid = vid;                   /* 2026-12-30: kept, a swapped device is
                                           checked against it */
    s_want_pid = pid;
    usb_acm_gap_start(&s_gap, idle_ms, now_ms());
    s_claimed = true;
    xSemaphoreGive(s_lock);
    (void)usb_acm_cli_reader_ensure();  /* again: a release's settle may
                                           have parked it meanwhile */

    ESP_LOGI(TAG, "the port is %s's (gap marking %s)", owner,
             idle_ms ? "on" : "off");
    return ESP_OK;
}

esp_err_t usb_acm_cli_release(const char *owner)
{
    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (!holds(owner))
    {
        xSemaphoreGive(s_lock);
        return ESP_ERR_INVALID_STATE;
    }

    s_claimed = false;
    memset(&s_ops, 0, sizeof(s_ops));
    s_ctx = NULL;
    s_owner[0] = '\0';
    writes_drain();                     /* its writes in flight end first */
    xSemaphoreGive(s_lock);
    usb_acm_cli_reader_settle();        /* off again if no switch wants it */

    ESP_LOGI(TAG, "the port was given back by %s", owner);
    return ESP_OK;
}

bool usb_acm_cli_claimed_by(char *out, size_t len)
{
    bool claimed = false;

    if (out != NULL && len > 0)
    {
        out[0] = '\0';
    }

    if (s_lock == NULL)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    claimed = s_claimed;

    if (claimed && out != NULL && len > 0)
    {
        snprintf(out, len, "%s", s_owner);
    }

    xSemaphoreGive(s_lock);
    return claimed;
}

/* ESP_OK; ESP_ERR_INVALID_STATE: not the owner; ESP_ERR_NOT_FOUND: the
   device bound is not the VID:PID it claimed (2026-12-30) */
static esp_err_t held_by(const char *owner)
{
    esp_err_t err;

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (!holds(owner))
    {
        err = ESP_ERR_INVALID_STATE;
    }
    else
    {
        err = bound_ok() ? ESP_OK : ESP_ERR_NOT_FOUND;
    }

    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t usb_acm_cli_line(const char *owner, uint32_t baud, uint8_t bits,
                           char parity, uint8_t stop, bool dtr, bool rts)
{
    static const char PARITY[] = "noems";   /* CDC: 0 none .. 4 space */
    const char *p = (parity != '\0') ? strchr(PARITY, parity) : NULL;
    struct cdc_line_coding lc;

    if (baud < ACM_BAUD_MIN || baud > ACM_BAUD_MAX || bits < 5 || bits > 8 ||
        p == NULL || (stop != 1 && stop != 2 && stop != 15))
    {
        return ESP_ERR_INVALID_ARG;
    }

    esp_err_t held = held_by(owner);

    if (held != ESP_OK)
    {
        return held;
    }

    lc.dwDTERate = baud;
    lc.bCharFormat = (stop == 1) ? 0 : (stop == 15) ? 1 : 2;
    lc.bParityType = (uint8_t)(p - PARITY);
    lc.bDataBits = bits;

    /* the bound chip's (CDC-ACM or CP210x): DTR and RTS in one request, no
       half state for an auto-reset circuit */
    return usb_acm_cli_port_line(&lc, dtr, rts);
}

esp_err_t usb_acm_cli_write(const char *owner, const uint8_t *data,
                            size_t len, uint32_t timeout_ms, size_t *written)
{
    size_t sent = 0;
    esp_err_t err;

    if (written != NULL)
    {
        *written = 0;
    }

    if (data == NULL && len > 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (s_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    /* counted in flight: a release waits for it (writes_drain) */
    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (!holds(owner) || !bound_ok())
    {
        err = holds(owner) ? ESP_ERR_NOT_FOUND : ESP_ERR_INVALID_STATE;
        xSemaphoreGive(s_lock);
        return err;
    }

    s_writing++;
    xSemaphoreGive(s_lock);
    err = usb_acm_cli_write_raw(data, len, timeout_ms, &sent);
    xSemaphoreTake(s_lock, portMAX_DELAY);
    s_writing--;
    xSemaphoreGive(s_lock);

    if (written != NULL)
    {
        *written = sent;
    }

    return err;
}

void usb_acm_cli_device(usb_acm_device_t *out)
{
    if (out == NULL)
    {
        return;
    }

    out->present = usb_acm_cli_connected();
    out->vid = s_vid;
    out->pid = s_pid;
    out->attaches = s_attaches;
    /* the chip behind it: "cdc" (CDC-ACM) or "cp210x" (the vendor bridge) */
    const char *w = usb_acm_cli_port();

    out->kind = (w != NULL && strcmp(w, "cp210x") == 0) ? "cp210x" : "cdc";
}

/* ---- the RX task's side -------------------------------------------------- */

bool usb_acm_claim_rx(const uint8_t *data, int r, int64_t t_ms)
{
    if (!s_claimed)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    if (!s_claimed)
    {
        xSemaphoreGive(s_lock);
        return false;
    }

    /* 2026-12-30: another device than the one claimed (swapped in after the
       claim): its bytes are not the owner's, the caller feeds them as if
       there were no claim */
    if (!bound_ok())
    {
        xSemaphoreGive(s_lock);
        return false;
    }

    if (r > 0)
    {
        bool gap = usb_acm_gap_bytes(&s_gap, t_ms);
        size_t taken = s_ops.rx(data, (size_t)r, gap,
                                usb_acm_gap_dropped(&s_gap), t_ms, s_ctx);

        usb_acm_gap_taken(&s_gap, (size_t)r, taken);
    }
    else if (usb_acm_gap_quiet(&s_gap, t_ms))
    {
        (void)s_ops.rx(NULL, 0, true, usb_acm_gap_dropped(&s_gap), t_ms, s_ctx);
    }

    xSemaphoreGive(s_lock);
    return true;
}

uint32_t usb_acm_claim_poll_ms(void)
{
    return s_claimed ? usb_acm_gap_poll_ms(&s_gap) : 200u;
}

void usb_acm_claim_ids(uint16_t vid, uint16_t pid)
{
    if (s_lock != NULL)
    {
        xSemaphoreTake(s_lock, portMAX_DELAY);
    }

    s_vid = vid;
    s_pid = pid;
    s_attaches++;

    if (s_lock != NULL)
    {
        xSemaphoreGive(s_lock);
    }
}

void usb_acm_claim_attached(void)
{
    if (s_lock == NULL)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* 2026-12-30: a device that is not the VID:PID claimed is not announced */
    if (s_claimed && ids_match())
    {
        usb_acm_gap_start(&s_gap, s_gap.idle_ms, now_ms());

        if (s_ops.attached != NULL)
        {
            s_ops.attached(s_ctx);
        }
    }

    xSemaphoreGive(s_lock);
}

void usb_acm_claim_detached(void)
{
    if (s_lock == NULL)
    {
        return;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* the ids are still the device's that went; one never announced is not
       announced gone (2026-12-30) */
    if (s_claimed && s_ops.detached != NULL && ids_match())
    {
        s_ops.detached(s_ctx);
    }

    xSemaphoreGive(s_lock);
}
