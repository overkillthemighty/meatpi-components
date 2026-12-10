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

static bool get_value(const char *name, double *v, uint32_t *age_s, void *ctx)
{
    (void)ctx;

    if (strchr(name, '.') != NULL)
    {
        char buf[32];
        char *end = NULL;

        if (event_manager_value_read(name, buf, sizeof(buf)) != ESP_OK)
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

void ml_report_init(void)
{
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
}

esp_err_t ml_report_send(const char *to, size_t *len_out, uint16_t *seq_out)
{
    const ml_config_t *cfg = ml_settings_config();
    uint32_t node = 0;
    const char *dest = (to != NULL && to[0] != 0) ? to : cfg->report_to;

    if (cfg->rep.n == 0 || s_lock == NULL)
    {
        return ESP_ERR_NOT_SUPPORTED;         /* no `report` list set */
    }
    if (!ml_resolve_to(dest, &node))
    {
        return ESP_ERR_INVALID_ARG;
    }

    /* the action worker, a script and HTTP may all ask: one frame at a time */
    xSemaphoreTake(s_lock, portMAX_DELAY);
    uint16_t seq = s_seq++;
    uint8_t flags = rtc_manager_time_valid() ? 1 : 0;
    size_t n = ml_rep_build(&cfg->rep, seq, (uint32_t)time(NULL), flags,
                            get_value, NULL, s_frame, sizeof(s_frame));
    esp_err_t err = (n > 0) ? ml_send_payload(node, ML_PORT_PRIVATE, s_frame, n,
                                              true, NULL)
                            : ESP_ERR_NO_MEM;
    xSemaphoreGive(s_lock);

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
