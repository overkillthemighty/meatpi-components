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
 * @file ble_manager_scan_restart.c
 * @brief The scan arbiter's restart (moved out of ble_manager_scan.c on
 *        2026-12-30, which had reached the size limit; the code is the
 *        arbiter's own, unchanged but for the names of the shared state):
 *        a scan that a wanted owner still holds can end under it (the host
 *        preempts it, resets, the controller fails), and is started again
 *        with the same parameters, generation and callback after a short
 *        wait, off the host's callback. New on 2026-12-30: the pause for a
 *        connect. NimBLE refuses ble_gap_connect() while a discovery runs,
 *        so the central (ble_manager_central.c) pauses the scan, which
 *        cancels the controller's scan and blocks every restart and start
 *        until blm_scan_resume(); the owner's state, parameters and
 *        callback stay, as in a restart. The decisions are pure
 *        (ble_manager_central_core.c, host-tested).
 */
#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "host/ble_hs.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"
#include "ble_manager_scan_priv.h"

static const char *TAG = "ble_manager";

static uint32_t s_resets;           /* host resets under a scan, since boot */

/* the restart waits for the host's sync; one that came already arms it */
static void wait_for_sync(void)
{
    __atomic_store_n(&g_sc.rs_after_sync, true, __ATOMIC_SEQ_CST);

    if (ble_hs_synced() &&
        __atomic_exchange_n(&g_sc.rs_after_sync, false, __ATOMIC_ACQ_REL))
    {
        (void)esp_timer_start_once(g_sc.rs_timer, 20 * 1000);
    }
}

/* a host reset under scan @p gen (the host task): the owner keeps it. Said
   and counted once per wait, whether the end or on_reset comes first */
void blm_scan_pause_for_reset(uint32_t gen)
{
    __atomic_store_n(&g_sc.rs_gen, gen, __ATOMIC_RELEASE);

    if (!__atomic_exchange_n(&g_sc.rs_after_sync, true, __ATOMIC_ACQ_REL))
    {
        s_resets++;

        if (blm_scan_log_kind(1))
        {
            ESP_LOGI(TAG, "scan for %s paused: the host was reset (%u since "
                     "boot); it starts again after the reset", g_sc.owner,
                     (unsigned)s_resets);
        }
    }
}

/* A scan that a wanted owner still holds can end under it: NimBLE aborts
   it to change the resolving list (reason BLE_HS_EPREEMPTED, a phone's
   identity stored), and on this build's controller an extended scan with
   no time limit can end too. A host reset also ends it (reason 0 too:
   NimBLE completes the scan before it calls the reset callback; the car,
   2026-12-29, every few seconds while Wi-Fi was away): that restart waits
   for the host's sync (blm_scan_host_synced). It is started again with
   the same parameters, generation and callback, so the owner sees no gap
   in its state. Not in the host's callback: after a master failure
   NimBLE resets its master state once the callback returns, which would
   forget a scan started there.
   The esp_timer task runs it; the count in g_sc.in_cb keeps a stop's barrier
   waiting while it runs, and a stop that comes first leaves another
   generation, which it then ignores */
void blm_scan_restart_cb(void *arg)
{
    uint32_t gen = __atomic_load_n(&g_sc.rs_gen, __ATOMIC_ACQUIRE);
    bool ok = false;
    bool mine = false;

    (void)arg;
    __atomic_fetch_add(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);

    if (!blm_scan_may_run(__atomic_load_n(&g_sc.paused, __ATOMIC_SEQ_CST)))
    {
        /* a connect is being made: its end starts the scan again */
        __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);
        return;
    }

    /* g_sc.cb too: a stop clears it (seq_cst) before its barrier reads the
       count, so either the barrier waits for this or this sees NULL */
    if (__atomic_load_n(&g_sc.cb, __ATOMIC_SEQ_CST) != NULL &&
        blm_scan_word_accepts(__atomic_load_n(&g_sc.word, __ATOMIC_SEQ_CST), gen))
    {
        if (!ble_hs_synced())
        {
            /* the host is being reset: its sync starts the scan again */
            wait_for_sync();
            __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        mine = true;

        int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &g_sc.dp,
                              blm_scan_disc_event, (void *)(uintptr_t)gen);
        /* EALREADY: a restart before this one started it (the timer and
           the sync both armed one); only this generation's scan runs */
        bool already = (rc == BLE_HS_EALREADY);

        ok = (rc == 0 || already);

        if (rc == BLE_HS_ETIMEOUT_HCI || rc == BLE_HS_ECONTROLLER)
        {
            /* the controller did not answer: NimBLE has queued a host
               reset (ble_hs_hci_cmd_tx), still synced now. Its sync starts
               the scan again; no timer, or it would fail the same way */
            __atomic_store_n(&g_sc.rs_after_sync, true, __ATOMIC_SEQ_CST);
            __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        if (!ok && !ble_hs_synced())
        {
            /* a reset began meanwhile: its sync starts it again */
            wait_for_sync();
            __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        /* a wait for the sync is left alone: a reset right after this
           start sets it, and a duplicate restart is EALREADY */
        if (already)
        {
            __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        if (ok && !blm_scan_word_accepts(__atomic_load_n(&g_sc.word,
                                                         __ATOMIC_SEQ_CST), gen))
        {
            /* ended meanwhile (a host reset): no scan may outlive its owner */
            (void)ble_gap_disc_cancel();
            ok = false;
            mine = false;
        }

        if (ok)
        {
            __atomic_store_n(&g_sc.started_ms, blm_scan_now_ms(), __ATOMIC_RELEASE);
            g_sc.restarts++;
        }

        if (!ok || blm_scan_log_kind(2))
        {
            ESP_LOGI(TAG, "scan for %s %s (%u %s since boot)", g_sc.owner,
                     ok ? "started again" : "could not be started again",
                     (unsigned)g_sc.restarts, g_sc.restarts == 1 ? "restart" : "restarts");
        }
    }

    __atomic_fetch_sub(&g_sc.in_cb, 1, __ATOMIC_SEQ_CST);

    if (mine && !ok)
    {
        blm_scan_ended(gen);
    }
}
/* ---- the pause for a connect (2026-12-30) -------------------------------------- */

/* The central is about to call ble_gap_connect(). Not the host task. Under the
   arbiter's lock, so that a start cannot slip in between: new starts and every
   restart wait (a start is refused "busy"), a restart already past its check
   finishes first (it would start the scan after the cancel below), then the
   controller's scan, if one runs, is cancelled. The owner's word, parameters
   and callback are left alone: it sees no change. */
void blm_scan_pause(void)
{
    blm_scan_lock();

    bool on = blm_scan_word_on(__atomic_load_n(&g_sc.word, __ATOMIC_SEQ_CST));
    blm_pause_act_t act = blm_scan_pause_act(on, g_sc.paused);

    __atomic_store_n(&g_sc.paused, true, __ATOMIC_SEQ_CST);

    for (int ms = 0; __atomic_load_n(&g_sc.in_cb, __ATOMIC_SEQ_CST) != 0 &&
                     ms < 2000 / portTICK_PERIOD_MS; ms++)
    {
        vTaskDelay(1);
    }

    if (act == BLM_PAUSE_CANCEL)
    {
        (void)ble_gap_disc_cancel();    /* BLE_HS_EALREADY: it had ended */
    }

    blm_scan_unlock();
}

/* The connect is over (any task, also the host's: no lock, no wait). A scan
   that its owner still holds starts again from the timer, as after any end. */
void blm_scan_resume(void)
{
    bool was = __atomic_exchange_n(&g_sc.paused, false, __ATOMIC_SEQ_CST);
    uint32_t w = __atomic_load_n(&g_sc.word, __ATOMIC_SEQ_CST);

    if (blm_scan_resume_act(was, blm_scan_word_on(w)) != BLM_RESUME_RESTART)
    {
        return;
    }

    uint32_t gen = blm_scan_word_gen(w);

    __atomic_store_n(&g_sc.rs_gen, gen, __ATOMIC_RELEASE);

    if (g_sc.rs_timer == NULL)
    {
        blm_scan_ended(gen);            /* no timer: an end is told to its owner */
        return;
    }

    /* a restart already pending (ESP_ERR_INVALID_STATE) does it */
    esp_err_t e = esp_timer_start_once(g_sc.rs_timer, 20 * 1000);

    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)
    {
        blm_scan_ended(gen);
    }
}

void blm_scan_host_reset(void)
{
    uint32_t w = __atomic_load_n(&g_sc.word, __ATOMIC_ACQUIRE);

    if (!blm_scan_word_on(w))
    {
        return;
    }

    if (g_sc.rs_timer != NULL)
    {
        /* the owner keeps its scan: the host's sync starts it again */
        blm_scan_pause_for_reset(blm_scan_word_gen(w));
        return;
    }

    if (blm_scan_log_kind(1))
    {
        ESP_LOGI(TAG, "scan for %s ended: the host was reset", g_sc.owner);
    }

    blm_scan_ended(blm_scan_word_gen(w));
}

void blm_scan_host_synced(void)
{
    if (!__atomic_exchange_n(&g_sc.rs_after_sync, false, __ATOMIC_ACQ_REL))
    {
        return;
    }

    uint32_t gen = __atomic_load_n(&g_sc.rs_gen, __ATOMIC_ACQUIRE);

    if (!blm_scan_word_accepts(__atomic_load_n(&g_sc.word, __ATOMIC_SEQ_CST), gen))
    {
        return;                         /* stopped meanwhile */
    }

    /* a restart already pending (ESP_ERR_INVALID_STATE) does it */
    esp_err_t e = esp_timer_start_once(g_sc.rs_timer, 20 * 1000);

    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)
    {
        blm_scan_ended(gen);
    }
}