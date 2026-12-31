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
    bool by_gen;                        /* @p only is a token: its generation must match */
    uint8_t gen;
} force_t;

#define ANY_LINK 0xFF

/* the host-task call copies its argument into 48 bytes (ble_manager_central.c): a
   bigger one would never be served and be run from the caller's task */
_Static_assert(sizeof(force_t) <= 48, "force_t does not fit the host-task call");

static void force_links(void *arg)
{
    const force_t *f = arg;

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_link_t *l = LINK(i);
        ble_manager_cev_t ev = { 0 };
        uint8_t st;
        uint8_t cause;
        uint16_t conn;
        bool mine;

        blm_cen_lock();
        st = l->state;
        conn = l->conn;
        mine = st != BLM_CL_FREE && blm_cen_force_gen_ok(f->by_gen, f->gen, l->gen) &&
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

        cause = l->cause;
        blm_cen_unlock();

        if (!mine)
        {
            continue;
        }

        if (st == BLM_CL_CONNECTING && !f->hard && ble_gap_conn_cancel() == 0)
        {
            continue;               /* its connect-failed event frees it */
        }

        /* DOWN only for a link that was UP, FAILED before it (2026-12-30), with the
           link's own cause (the MTU timeout) when it has one */
        const blm_force_ev_t fe = blm_cen_force_event(st, cause, f->status);

        if (st == BLM_CL_UP || st == BLM_CL_MTU)
        {
            blm_cen_gatt_fail_all(l, fe.status);
        }

        ev.kind = (ble_manager_cev_kind_t)fe.kind;
        ev.status = fe.status;
        ev.reason = BLM_CEN_REASON_LOCAL;

        if (conn != BLE_HS_CONN_HANDLE_NONE)
        {
            (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }

        ESP_LOGI(TAG, "central link %u ended by force", (unsigned)(i + 1));
        blm_cen_mtu_timer_stop((uint8_t)i);     /* stopped only: deinit is after the host parks */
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

/* the forced end, on the host task (waits for it). Only a host task that is
   known not to run (the stack is down: nothing serves the queue) lets the work
   be done here, in line. A host task that is busy (the call's mutex is held by
   an earlier call that may still be in it, or this call was taken back unstarted)
   is waited for and asked again; still busy after BLM_FORCE_TRIES: no link is
   touched, so two tasks never run the forced end at once (2026-12-30). A call
   the host task started and has not ended is not run again from here. */
static void force_run(force_t *f)
{
    if (blm_gatt_on_host_task())
    {
        f->hard = true;             /* it cannot wait for the cancel's event */
        force_links(f);
        return;
    }

    for (unsigned tries = 1;; tries++)
    {
        blm_run_t r = blm_cen_on_host(force_links, f, sizeof(*f), tries * 1000);

        switch (blm_cen_force_act(r, tries))
        {
            case BLM_FORCE_INLINE:
                ESP_LOGW(TAG, "the host task does not run: central links ended from here");
                f->hard = true;
                force_links(f);
                return;

            case BLM_FORCE_RETRY:
                continue;

            case BLM_FORCE_GIVE_UP:
                ESP_LOGE(TAG, "the host task is busy with an earlier central call after %u "
                         "tries: links not forced", (unsigned)tries);
                return;

            default:
                if (r == BLM_RUN_WEDGED)
                {
                    ESP_LOGE(TAG, "the host task is stuck in an earlier central call: "
                             "links not forced");
                }

                return;
        }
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

void blm_cen_force_link(uintptr_t token, uint8_t status)
{
    /* the slot may have been freed and reused while the call waited for the host
       task: only this use of it (its generation) is ended (2026-12-30) */
    force_t f = { .hard = true, .status = status, .only = (uint8_t)(token & 0xFF),
                  .by_gen = true, .gen = (uint8_t)(token >> 8) };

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

    /* a link still held is freed in blm_central_host_stopped(), once the host
       task is parked: while it runs, no other task may end a link by force */
    blm_cen_kick_enable(false);
}

/* 2026-12-30: nimble_port_stop() has returned and the host task is parked, so
   nothing queued or firing is left and nothing runs beside this. The links the
   stack going down could not end are freed here, and the callouts are
   deinitialised, in this one place, before nimble_port_deinit() frees the pool
   they live in */
void blm_central_host_stopped(void)
{
    if (!links_free(NULL))
    {
        ESP_LOGW(TAG, "central links left at the host's stop: freed");
        force_t f = { .all = true, .hard = true, .status = BLE_MANAGER_CERR_BT_OFF,
                      .only = ANY_LINK };

        force_links(&f);
    }

    blm_cen_mtu_timers_down();
    blm_cen_events_down();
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
