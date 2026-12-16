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
 * @file autopid_park_close.c
 * @brief The end of a park's session on the chip (autopid_park.c): the
 *        monitor stopped and drained, the claim released, `ATCAF1`. Out of
 *        autopid_park.c 2026-12-15 (700-line rule); behaviour unchanged but
 *        for the result, which says whether `ATCAF1` was sent.
 */
#include "autopid_park.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "obd_chip.h"

#include "autopid_private.h"
#include "autopid_runner_private.h"
#include "autopid_transport.h"

static const char *TAG = "autopid";

#define AP_PARK_SLICE       pdMS_TO_TICKS(50)
#define AP_PARK_DRAIN_US    (1000LL * 1000)
#define AP_PARK_APP_US      (300LL * 1000)        /* an app's STOPPED + '>'  */

/** Drain to the prompt within @p us. @return seen. */
static bool park_drain(QueueHandle_t q, int64_t us)
{
    int64_t deadline = esp_timer_get_time() + us;
    obd_chunk_t c;

    while (esp_timer_get_time() < deadline)
    {
        if (xQueueReceive(q, &c, AP_PARK_SLICE) != pdTRUE)
        {
            continue;
        }

        for (uint16_t i = 0; i < c.len; i++)
        {
            if (c.data[i] == '>')
            {
                return true;
            }
        }
    }

    return false;
}

bool ap_park_session_close(QueueHandle_t q, bool prompt_seen, bool client,
                           bool hold)
{
    if (!prompt_seen)
    {
        if (client)
        {
            /* the app's byte stopped the monitor: its STOPPED and prompt
               are on the way; nothing of ours may follow its byte */
            (void)park_drain(q, AP_PARK_APP_US);
        }
        else
        {
            bool done = false;

            for (int attempt = 0; attempt < 2 && !done; attempt++)
            {
                (void)ap_be()->monitor_stop();
                done = park_drain(q, AP_PARK_DRAIN_US);
            }

            if (!done)
            {
                ESP_LOGW(TAG, "park: no prompt after the monitor stop (x2)");
            }
        }
    }

    ap_be()->unsubscribe(q);

    if (hold)
    {
        (void)ap_park_monitor_end();
    }
    else
    {
        ap_be()->release();
    }

    char resp[64];
    bool caf1 = !client &&
                ap_base_request_tr("ATCAF1", resp, sizeof(resp),
                                   AP_PARK_SETUP, NULL) == ESP_OK;

    if (!caf1)
    {
        /* the baseline restore before the next row type puts it back */
        ap_base_mem()->moved |= AP_SETS_RAW;
    }

    ap_runner_reset(); /* the chip moved under the PID runner */
    return caf1;
}
