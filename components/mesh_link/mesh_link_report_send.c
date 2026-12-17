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
 * @file mesh_link_report_send.c
 * @brief One telemetry frame from live values (2026-12-09).
 *
 * The `report` dictionary names values the way a rule template does: a
 * plain name is an AutoPID parameter (its age from the sample time), a
 * dotted one (`battery.voltage`, `time.epoch`) is any other pull value
 * (age 0). Unknown or never-sampled values are left out of the frame. Sent
 * as a want_ack DM on Meshtastic's private port, so the home side knows it
 * came from this node (PKI) and the node retries it.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "autopid.h"
#include "event_manager.h"
#include "rtc_manager.h"

#include "mesh_link_private.h"

static uint8_t s_frame[ML_TEXT_MAX] EXT_RAM_BSS_ATTR;
static uint16_t s_seq;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;

/* the report waiting for its ACK (2026-12-10): one at a time, a new one
 * supersedes it */
typedef struct
{
    bool     active;
    uint32_t id;
    uint32_t dest;
    int64_t  sent_us;
    uint8_t  retries_left;
} pend_t;

static pend_t s_pend;
static int64_t s_last_report_us;
static uint32_t s_delivered;
static uint32_t s_failed;
static uint32_t s_retries;
static uint32_t s_skipped;

#define ML_ACTIVE_FRESH_S 300   /* an older "active" sample = not active */

static bool get_value(const char *name, double *v, uint32_t *age_s, void *ctx)
{
    (void)ctx;

    if (strchr(name, '.') != NULL)
    {
        char buf[32];
        char *end = NULL;

        if (event_manager_value_read(name, buf, sizeof(buf), NULL) != ESP_OK)
        {
            return false;
        }
        *v = strtod(buf, &end);
        *age_s = 0;
        return end != buf;                    /* "null", text: no reading */
    }

    int64_t ts = 0;
    if (autopid_get_value(name, v, &ts) != ESP_OK)
    {
        return false;
    }
    int64_t now = esp_timer_get_time();
    *age_s = (ts > 0 && now >= ts) ? (uint32_t)((now - ts) / 1000000)
                                   : UINT32_MAX;
    return true;
}

/* the car is "active" when the named value is > 0 and fresh; no name = always */
static bool car_active(const ml_config_t *cfg)
{
    double v = 0;
    uint32_t age = 0;

    if (cfg->report_active[0] == 0)
    {
        return true;
    }
    return get_value(cfg->report_active, &v, &age, NULL) && v > 0.0 &&
           age <= ML_ACTIVE_FRESH_S;
}

/* build a frame from the values as they are NOW and send it; s_lock held */
static esp_err_t send_frame(const ml_config_t *cfg, uint32_t node, uint32_t *id,
                            size_t *len_out, uint16_t *seq_out)
{
    uint16_t seq = s_seq++;
    uint8_t flags = rtc_manager_time_valid() ? 1 : 0;
    size_t n = ml_rep_build(&cfg->rep, seq, (uint32_t)time(NULL), flags,
                            get_value, NULL, s_frame, sizeof(s_frame));
    esp_err_t err = (n > 0) ? ml_send_payload(node, cfg->report_port, s_frame, n,
                                              true, id)
                            : ESP_ERR_NO_MEM;

    ml_stats_report(err == ESP_OK, n);
    if (len_out != NULL)
    {
        *len_out = n;
    }
    if (seq_out != NULL)
    {
        *seq_out = seq;
    }
    return err;
}

void ml_report_init(void)
{
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
}

esp_err_t ml_report_send(const char *to, size_t *len_out, uint16_t *seq_out)
{
    const ml_config_t *cfg = ml_settings_config();
    uint32_t node = 0;
    uint32_t id = 0;
    const char *dest = (to != NULL && to[0] != 0) ? to : cfg->report_to;

    if (cfg->rep.n == 0 || s_lock == NULL)
    {
        return ESP_ERR_NOT_SUPPORTED;         /* no `report` list set */
    }
    if (!ml_resolve_to(dest, &node))
    {
        return ESP_ERR_INVALID_ARG;
    }

    /* the action worker, a script, HTTP and the retry tick: one at a time */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    esp_err_t err = send_frame(cfg, node, &id, len_out, seq_out);
    int64_t now = esp_timer_get_time();
    s_last_report_us = now;
    if (err == ESP_OK)
    {
        s_pend.active = true;                 /* supersedes a pending one */
        s_pend.id = id;
        s_pend.dest = node;
        s_pend.sent_us = now;
        s_pend.retries_left = cfg->report_retries;
    }
    xSemaphoreGive(s_lock);
    return err;
}

esp_err_t ml_report_scheduled(const char *to)
{
    const ml_config_t *cfg = ml_settings_config();
    int64_t now = esp_timer_get_time();

    if (cfg->report_idle_s > 0 && s_last_report_us != 0 && !car_active(cfg) &&
        now - s_last_report_us < (int64_t)cfg->report_idle_s * 1000000LL)
    {
        s_skipped++;                          /* idle and not due yet */
        return ESP_OK;
    }
    return ml_report_send(to, NULL, NULL);
}

void ml_report_on_routing(uint32_t from, uint32_t request_id, uint32_t error)
{
    if (s_lock == NULL)
    {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pend.active && request_id == s_pend.id)
    {
        if (error == 0 && from == s_pend.dest)
        {
            s_delivered++;                    /* the destination's own ACK */
            s_pend.active = false;
        }
        else if (error != 0)
        {
            s_pend.sent_us = 0;               /* a NAK: retry at the next tick */
        }
        /* error 0 from anyone else (our node's own bookkeeping, a relay):
         * not a delivery, keep waiting */
    }
    xSemaphoreGive(s_lock);
}

void ml_report_on_pki_refused(uint32_t request_id)
{
    if (s_lock == NULL)
    {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pend.active && request_id == s_pend.id)
    {
        s_failed++;                           /* the node will not send it PKI:
                                               * a retry only repeats that */
        s_pend.active = false;
    }
    xSemaphoreGive(s_lock);
}

void ml_report_tick(int64_t now_us)
{
    const ml_config_t *cfg = ml_settings_config();

    if (s_lock == NULL || !s_pend.active)
    {
        return;
    }
    xSemaphoreTake(s_lock, portMAX_DELAY);
    if (s_pend.active &&
        now_us - s_pend.sent_us >= (int64_t)cfg->report_ack_s * 1000000LL)
    {
        uint32_t id = 0;

        if (s_pend.retries_left == 0 ||
            send_frame(cfg, s_pend.dest, &id, NULL, NULL) != ESP_OK)
        {
            s_failed++;
            s_pend.active = false;
        }
        else
        {
            s_retries++;                      /* fresh data, new id */
            s_pend.retries_left--;
            s_pend.id = id;
            s_pend.sent_us = now_us;
        }
    }
    xSemaphoreGive(s_lock);
}

void ml_report_counts(ml_stats_t *st)
{
    st->reports_delivered = s_delivered;
    st->reports_failed = s_failed;
    st->report_retries = s_retries;
    st->reports_skipped = s_skipped;
}
