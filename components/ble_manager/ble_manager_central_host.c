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
 * @file ble_manager_central_host.c
 * @brief The central's calls into the NimBLE host task (moved out of
 *        ble_manager_central.c on 2026-12-30, which had reached the size
 *        limit; the code is unchanged but for the events' deinit): the kick
 *        that makes the host task run the queued requests, and
 *        blm_cen_on_host(), one call at a time on the host task. Both ride on
 *        NPL events of the host's queue. Those are made at each stack
 *        bring-up (blm_cen_kick_enable(true)) and deinitialised in one place,
 *        blm_cen_events_down(), after the host task parked and before
 *        nimble_port_deinit() frees the NPL pool they live in.
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

static const char *TAG = "ble_manager";

static struct ble_npl_event s_kick_ev;
static bool s_kick_ready;
static bool s_ev_made;              /* the two events are initialised (2026-12-30) */
/* the host-task call (blm_cen_on_host): one at a time */
static struct ble_npl_event s_rpc_ev;
static SemaphoreHandle_t s_rpc_mtx;
static StaticSemaphore_t s_rpc_mtx_buf;
static void (*s_rpc_fn)(void *);
static uint8_t s_rpc_arg[48];       /* a copy of the caller's argument */
static blm_rpc_t s_rpc;

static void kick_fn(struct ble_npl_event *ev)
{
    (void)ev;
    blm_cen_gatt_pump();
}

static void rpc_fn(struct ble_npl_event *ev)
{
    void (*fn)(void *);
    uint8_t local[sizeof(s_rpc_arg)];

    (void)ev;

    if (!blm_rpc_start(&s_rpc))
    {
        return;                         /* its caller took it back */
    }

    fn = s_rpc_fn;                      /* the caller may go on (and be followed) */
    memcpy(local, s_rpc_arg, sizeof(local));
    fn(local);
    blm_rpc_finish(&s_rpc);
}

void blm_cen_kick_enable(bool on)
{
    if (on)
    {
        ble_npl_event_init(&s_kick_ev, kick_fn, NULL);
        ble_npl_event_init(&s_rpc_ev, rpc_fn, NULL);
        s_ev_made = true;

        if (s_rpc_mtx == NULL)
        {
            s_rpc_mtx = xSemaphoreCreateMutexStatic(&s_rpc_mtx_buf);
        }
    }

    s_kick_ready = on;
}

/* 2026-12-30: the one place the kick and RPC events are deinitialised: after
   nimble_port_stop() and the host task's park (nothing queued or firing, and
   blm_cen_kick_enable(false) came first, so nothing posts them), before
   nimble_port_deinit() frees the NPL pool they were made in. They are made
   again at the next bring-up. */
void blm_cen_events_down(void)
{
    if (s_ev_made)
    {
        s_kick_ready = false;
        ble_npl_event_deinit(&s_kick_ev);
        ble_npl_event_deinit(&s_rpc_ev);
        memset(&s_kick_ev, 0, sizeof(s_kick_ev));
        memset(&s_rpc_ev, 0, sizeof(s_rpc_ev));
        s_ev_made = false;
    }
}

/* run @p fn on the host task (2026-12-30): the forced end of links must not
   race the requests the host task is running on them. The mutex is given back
   on every path. A call that did not start in time is taken back (it never
   runs); one that started is waited for, 5 s more, and is never run a second
   time from here. */
#define RPC_STARTED_WAIT_MS 5000

static bool rpc_wait(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10)
    {
        if (blm_rpc_state(&s_rpc) == BLM_RPC_DONE)
        {
            return true;
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }

    return blm_rpc_state(&s_rpc) == BLM_RPC_DONE;
}

blm_run_t blm_cen_on_host(void (*fn)(void *), const void *arg, size_t n, uint32_t wait_ms)
{
    uint8_t local[sizeof(s_rpc_arg)];
    blm_run_t out = BLM_RUN_DONE;

    if (n > sizeof(s_rpc_arg))
    {
        return BLM_RUN_NEVER;
    }

    if (blm_gatt_on_host_task())
    {
        memcpy(local, arg, n);
        fn(local);
        return BLM_RUN_DONE;
    }

    if (!s_kick_ready || s_rpc_mtx == NULL)
    {
        return BLM_RUN_NEVER;           /* the host task serves no call */
    }

    if (xSemaphoreTake(s_rpc_mtx, pdMS_TO_TICKS(wait_ms)) != pdTRUE)
    {
        return BLM_RUN_BUSY;            /* the holder may be in the host task (2026-12-30) */
    }

    if (blm_rpc_state(&s_rpc) == BLM_RPC_RUNNING)
    {
        xSemaphoreGive(s_rpc_mtx);      /* an earlier call is still in the host task */
        return BLM_RUN_WEDGED;
    }

    s_rpc_fn = fn;
    memset(s_rpc_arg, 0, sizeof(s_rpc_arg));
    memcpy(s_rpc_arg, arg, n);
    blm_rpc_arm(&s_rpc);
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_rpc_ev);

    if (!rpc_wait(wait_ms))
    {
        if (blm_rpc_take_back(&s_rpc))
        {
            ble_npl_eventq_remove(nimble_port_get_dflt_eventq(), &s_rpc_ev);
            out = BLM_RUN_BUSY;         /* it did not start, and cannot now */
        }
        else if (!rpc_wait(RPC_STARTED_WAIT_MS))
        {
            ESP_LOGE(TAG, "the host task has not ended a central call in %u s",
                     (unsigned)((wait_ms + RPC_STARTED_WAIT_MS) / 1000));
            out = BLM_RUN_WEDGED;
        }
    }

    xSemaphoreGive(s_rpc_mtx);
    return out;
}

/* a request was queued: the host task runs it */
void blm_cen_kick(void)
{
    if (s_kick_ready)
    {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_kick_ev);
    }
}
