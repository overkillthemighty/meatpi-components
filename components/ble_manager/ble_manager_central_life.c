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
 * @file ble_manager_central_life.c
 * @brief The central's end (2026-12-30): the owner's barrier
 *        (ble_manager_central_end_owner), the links held, and what the
 *        stack's lifetime does to the links: Bluetooth stopping ends each one
 *        with the cause "bluetooth_off" and a host reset, which takes them
 *        without an event, says the same. Part of ble_manager_central.c, which
 *        has the table and the calls.
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "host/ble_hs.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

#define LINK(i) blm_cen_link_at((uint8_t)(i))

static const char *TAG = "ble_manager";

/* A forced end (2026-12-30): runs on the host task, the one task that runs the
   requests of a link, so it cannot race one (it ran on the caller's task and
   could pop and free the same request as the host did). @p owner NULL: every
   link. A connect in progress is cancelled in the controller and its
   connect-failed event frees the slot and resumes the scan; @p hard frees it
   at once instead (the host is going or gone, or the cancel found nothing to
   cancel). */
typedef struct
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    bool all;
    bool hard;
    uint8_t status;
    uint8_t only;                       /* one link (0-based), or ANY_LINK */
} force_t;

#define ANY_LINK 0xFF

static void force_links(void *arg)
{
    const force_t *f = arg;

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_link_t *l = LINK(i);
        ble_manager_cev_t ev = { 0 };
        uint8_t st;
        uint16_t conn;
        bool mine;

        blm_cen_lock();
        st = l->state;
        conn = l->conn;
        mine = st != BLM_CL_FREE &&
               (f->only != ANY_LINK ? f->only == i
                                    : (f->all || strcmp(l->owner, f->owner) == 0));

        if (mine)
        {
            l->ending = true;

            if (l->cause == 0)
            {
                l->cause = f->status;
            }

            if (st == BLM_CL_CONNECTING)
            {
                l->cancelled = true;
            }
        }

        blm_cen_unlock();

        if (!mine)
        {
            continue;
        }

        if (st == BLM_CL_CONNECTING && !f->hard && ble_gap_conn_cancel() == 0)
        {
            continue;               /* its connect-failed event frees it */
        }

        if (st == BLM_CL_UP || st == BLM_CL_MTU)
        {
            blm_cen_gatt_fail_all(l, f->status);
            ev.kind = BLE_MANAGER_CEV_DOWN;
        }
        else
        {
            ev.kind = BLE_MANAGER_CEV_FAILED;
        }

        ev.status = f->status;
        ev.reason = BLM_CEN_REASON_LOCAL;

        if (conn != BLE_HS_CONN_HANDLE_NONE)
        {
            (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }

        ESP_LOGI(TAG, "central link %u ended by force", (unsigned)(i + 1));
        blm_cen_mtu_timer_free((uint8_t)i);     /* its callout must not outlive the link */
        blm_cen_emit_free(l, &ev);
    }

    /* the scan comes back unless a cancelled connect is still to end (its event resumes it) */
    bool connecting = false;

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        connecting = connecting || LINK(i)->state == BLM_CL_CONNECTING;
    }

    blm_cen_unlock();

    if (!connecting)
    {
        blm_scan_resume();
    }
}

/* the forced end, on the host task (waits for it). A call that was taken back
   never ran: the host task does not serve its queue (the stack is down or
   gone), nothing races the work, and it is done here. A call the host task
   started and has not ended is not run again from here (2026-12-30). */
static void force_run(force_t *f)
{
    if (blm_gatt_on_host_task())
    {
        f->hard = true;             /* it cannot wait for the cancel's event */
        force_links(f);
        return;
    }

    blm_run_t r = blm_cen_on_host(force_links, f, sizeof(*f), 1000);

    if (r == BLM_RUN_NEVER)
    {
        r = blm_cen_on_host(force_links, f, sizeof(*f), 2000);      /* once more */
    }

    if (r == BLM_RUN_NEVER)
    {
        ESP_LOGW(TAG, "the host task does not answer: central links ended from here");
        f->hard = true;
        force_links(f);
    }
    else if (r == BLM_RUN_WEDGED)
    {
        ESP_LOGE(TAG, "the host task is stuck in an earlier central call: links not forced");
    }
}

static void force_on_host(const char *owner, uint8_t status, bool hard)
{
    force_t f = { .all = (owner == NULL), .hard = hard, .status = status, .only = ANY_LINK };

    if (owner != NULL)
    {
        strlcpy(f.owner, owner, sizeof(f.owner));
    }

    force_run(&f);
}

void blm_cen_force_link(uint8_t idx, uint8_t status)
{
    force_t f = { .hard = true, .status = status, .only = idx };

    force_run(&f);
}

static bool links_free(const char *owner)
{
    bool free_all = true;

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE &&
            (owner == NULL || strcmp(LINK(i)->owner, owner) == 0))
        {
            free_all = false;
        }
    }

    blm_cen_unlock();
    return free_all;
}

/* the links end and the slots free, or @p max_ms pass (never on the host task) */
static void wait_free(const char *owner, int max_ms)
{
    for (int ms = 0; ms < max_ms && !links_free(owner); ms += 10)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

#define BARRIER_MAX_MS 5000     /* a callback only copies and wakes: more is a bug */

void ble_manager_central_end_owner(const char *owner)
{
    if (owner == NULL || owner[0] == '\0')
    {
        return;
    }

    if (blm_gatt_on_host_task())
    {
        ESP_LOGE(TAG, "ble_manager_central_end_owner() on the host task: refused");
        return;
    }

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE && strcmp(LINK(i)->owner, owner) == 0)
        {
            LINK(i)->cb = NULL;           /* nothing more for the owner */
            LINK(i)->ending = true;
        }
    }

    blm_cen_unlock();

    /* the barrier, for this owner's callbacks only and bounded (2026-12-30): a
       callback in flight finishes (it only copies and wakes) */
    for (int ms = 0; blm_cen_cb_busy(owner) != 0; ms++)
    {
        vTaskDelay(1);

        if (ms * (int)portTICK_PERIOD_MS >= BARRIER_MAX_MS)
        {
            ESP_LOGE(TAG, "a central event callback of %s has run for %d s: not waited for",
                     owner, BARRIER_MAX_MS / 1000);
            break;
        }
    }

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_lock();

        bool mine = LINK(i)->state != BLM_CL_FREE && strcmp(LINK(i)->owner, owner) == 0;

        blm_cen_unlock();

        if (mine)
        {
            (void)blm_cen_end_link(LINK(i));
        }
    }

    wait_free(owner, 2000);

    if (!links_free(owner))
    {
        ESP_LOGW(TAG, "central links of %s did not end in 2 s: forced", owner);
        force_on_host(owner, BLE_MANAGER_CERR_DISCONNECTED, false);
        wait_free(owner, 1000);     /* a cancelled connect's event */
    }
}

size_t ble_manager_central_links(const char *owner)
{
    size_t n = 0;

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE &&
            (owner == NULL || strcmp(LINK(i)->owner, owner) == 0))
        {
            n++;
        }
    }

    blm_cen_unlock();
    return n;
}

/* ---- the stack's lifetime --------------------------------------------------------------- */

void blm_central_stack_up(void)
{
    blm_cen_set_stopping(false);
    blm_cen_kick_enable(true);
}

/* before the host stops: every link is ended (DOWN with the cause
   "bluetooth_off" is delivered), the slots are free when it returns */
void blm_central_stack_down(void)
{
    blm_cen_set_stopping(true);
    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_link_t *l = LINK(i);

        if (l->state != BLM_CL_FREE && l->cause == 0)
        {
            l->cause = BLE_MANAGER_CERR_BT_OFF;
        }
    }

    blm_cen_unlock();

    if (!links_free(NULL) && !blm_gatt_on_host_task())
    {
        for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
        {
            blm_cen_lock();

            bool used = LINK(i)->state != BLM_CL_FREE;

            blm_cen_unlock();

            if (used)
            {
                (void)blm_cen_end_link(LINK(i));
            }
        }

        wait_free(NULL, 2000);
    }

    if (!links_free(NULL))
    {
        force_on_host(NULL, BLE_MANAGER_CERR_BT_OFF, false);
        wait_free(NULL, 1000);
    }

    if (!links_free(NULL))
    {
        force_on_host(NULL, BLE_MANAGER_CERR_BT_OFF, true);     /* the host goes now */
    }

    blm_cen_kick_enable(false);
    /* nimble_port_deinit() frees the pool the callouts live in: none may be
       left pointing into it (2026-12-30) */
    blm_cen_mtu_timers_down();
}

/* the host task: the host was reset; its events came first (on_disconnect and
   on_connect say bluetooth_off while the host is out of sync), this takes what
   is left */
void blm_central_host_reset(void)
{
    force_t f = { .all = true, .hard = true, .status = BLE_MANAGER_CERR_BT_OFF,
                  .only = ANY_LINK };

    force_links(&f);
}

size_t blm_central_snapshot(blm_central_info_t *out, size_t max)
{
    size_t n = 0;
    uint32_t now = blm_cen_now_ms();

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX && n < max; i++)
    {
        const blm_cen_link_t *l = LINK(i);

        if (l->state == BLM_CL_FREE)
        {
            continue;
        }

        out[n].link = (uint8_t)(i + 1);
        strlcpy(out[n].owner, l->owner, sizeof(out[n].owner));
        out[n].addr_type = l->peer.addr_type;
        out[n].mtu = l->state == BLM_CL_UP ? l->mtu : 0;
        out[n].up_s = l->state == BLM_CL_UP ? (now - l->up_ms) / 1000 : 0;
        out[n].notify_dropped = l->notify_dropped;
        n++;
    }

    blm_cen_unlock();
    return n;
}
