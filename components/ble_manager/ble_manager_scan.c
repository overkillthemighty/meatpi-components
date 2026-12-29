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
 * @file ble_manager_scan.c
 * @brief The scan arbiter (2026-12-28): one passive ble_gap_disc() for the
 *        whole firmware, owned by a name. The judgement is pure
 *        (ble_manager_scan_core.c); this file takes the controller's
 *        reports on the host task, hands each to the owner's callback
 *        inline (the callback copies and wakes: it never blocks), and ends
 *        the scan when the owner stops it or the stack goes down.
 *
 * Advertising and the phone link are not touched: a scan is an activity of
 * its own in the controller, or the controller refuses it. The stop is a
 * barrier: when ble_manager_scan_stop() returns, the owner's callback is
 * not running and will not run again, so the owner may free what it fed.
 * The wait has no limit (the callback only copies and wakes); it is never
 * made on the host task, which would wait for itself.
 *
 * The state is one word (generation and "on", blm_scan_word_*): an event
 * of an old scan finds another generation and does nothing, so a late
 * DISC_COMPLETE can never end a newer scan. A flag set under the lock in
 * the stack's shutdown refuses starts until the stack is up again, so a
 * scan never outlives the host (2026-12-28, review).
 */
#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"

#include "ble_manager_ctrl.h"
#include "ble_manager_private.h"

static const char *TAG = "ble_manager";

static SemaphoreHandle_t s_lock;    /* start and stop; never the host task */
static StaticSemaphore_t s_lock_buf;
static char s_owner[BLE_MANAGER_SCAN_OWNER_LEN];
static ble_manager_adv_cb_t s_cb;   /* NULL: reports are dropped           */
static void *s_ctx;
static uint32_t s_word;             /* blm_scan_word_*: generation, on     */
static bool s_stopping;             /* the stack goes down (under s_lock)  */
static int s_in_cb;                 /* the host task is in the callback    */
static char s_why_buf[64];
static const char *s_why = "";
static bool s_cost_logged;
static uint32_t s_ext_dropped;      /* extended reports not given (2026-12-28) */
static struct ble_gap_disc_params s_dp;     /* what a resume starts again with */

static int disc_event(struct ble_gap_event *event, void *arg);

void blm_scan_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

const char *ble_manager_scan_error(void)
{
    return s_why;
}

static bool is_on(void)
{
    return blm_scan_word_on(__atomic_load_n(&s_word, __ATOMIC_ACQUIRE));
}

bool ble_manager_scanning(char *owner, size_t len)
{
    bool on = is_on();

    /* the owner's name is written under the lock before the word says on
       and cleared after it says off: a copy taken while on is the owner's */
    if (owner != NULL && len > 0)
    {
        owner[0] = '\0';

        if (on)
        {
            strlcpy(owner, s_owner, len);
        }
    }

    return on;
}

/* ---- the host task's side ----------------------------------------------- */

static void deliver(const ble_addr_t *a, int8_t rssi, uint8_t event_type,
                    const uint8_t *data, uint8_t len, uint32_t gen)
{
    ble_manager_adv_t adv;

    /* the barrier: in_cb first, then the callback pointer (stop does the
       opposite order, sequentially consistent on both sides) */
    __atomic_store_n(&s_in_cb, 1, __ATOMIC_SEQ_CST);

    ble_manager_adv_cb_t cb = __atomic_load_n(&s_cb, __ATOMIC_SEQ_CST);

    /* only a report of the scan that runs: after a stop, a host reset or a
       DISC_COMPLETE (the word is off or in a newer generation) nothing
       reaches the callback, whatever the stack still delivers (2026-12-28) */
    if (cb != NULL && len <= sizeof(adv.data) &&
        blm_scan_word_accepts(__atomic_load_n(&s_word, __ATOMIC_SEQ_CST), gen))
    {
        for (int i = 0; i < 6; i++)
        {
            adv.addr[i] = a->val[5 - i];        /* NimBLE is little endian */
        }

        adv.addr_type = a->type;
        adv.rssi = rssi;
        adv.event_type = event_type;
        adv.len = len;
        memcpy(adv.data, data, len);
        cb(&adv, s_ctx);
    }

    __atomic_store_n(&s_in_cb, 0, __ATOMIC_SEQ_CST);
}

/* scan @p gen ended on its own (the controller, a host reset): only that
   generation, only once. The callback pointer stays (nothing more comes;
   the next start or stop replaces it) */
static void ended(uint32_t gen)
{
    uint32_t w = __atomic_load_n(&s_word, __ATOMIC_ACQUIRE);
    uint32_t n;

    while (blm_scan_word_complete(w, gen, &n))
    {
        if (__atomic_compare_exchange_n(&s_word, &w, n, false,
                                        __ATOMIC_ACQ_REL, __ATOMIC_ACQUIRE))
        {
            blm_state_changed();
            return;
        }
    }
}

/* a log line of @p kind (0 host ended it, 1 host reset, 2 resumed), one
   in 10 s */
static bool log_due(int kind)
{
    static int64_t last[3];

    return blm_scan_log_due(&last[kind], esp_timer_get_time() / 1000);
}

/* NimBLE aborted the scan to change the resolving list (a phone's identity
   stored, the RPA timer): BLE_GAP_EVENT_DISC_COMPLETE with reason
   BLE_HS_EPREEMPTED, which the stack's header says the application starts
   again. Done here, on the host task, in the generation that runs; a stop
   that comes meanwhile waits for it at its barrier and cancels the new one */
static bool resume(uint32_t gen)
{
    static uint32_t resumes;            /* since boot, for the log line */
    bool ok = false;

    __atomic_store_n(&s_in_cb, 1, __ATOMIC_SEQ_CST);

    if (blm_scan_word_accepts(__atomic_load_n(&s_word, __ATOMIC_SEQ_CST), gen))
    {
        ok = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &s_dp,
                          disc_event, (void *)(uintptr_t)gen) == 0;
        resumes += ok ? 1 : 0;

        if (!ok || log_due(2))
        {
            ESP_LOGI(TAG, "scan for %s %s after the host preempted it (%u "
                     "resumes since boot)", s_owner,
                     ok ? "resumed" : "could not be resumed",
                     (unsigned)resumes);
        }
    }

    __atomic_store_n(&s_in_cb, 0, __ATOMIC_SEQ_CST);
    return ok;
}

static int disc_event(struct ble_gap_event *event, void *arg)
{
    uint32_t gen = (uint32_t)(uintptr_t)arg;

    if (event->type == BLE_GAP_EVENT_DISC)
    {
        const struct ble_gap_disc_desc *d = &event->disc;

        deliver(&d->addr, d->rssi, d->event_type, d->data, d->length_data, gen);
    }
#if MYNEWT_VAL(BLE_EXT_ADV)
    else if (event->type == BLE_GAP_EVENT_EXT_DISC)
    {
        /* every report of this build's host (2026-12-28: nothing reached the
           add-on before this branch) */
        const struct ble_gap_ext_disc_desc *d = &event->ext_disc;
        uint8_t type;

        if (blm_ext_report(d->props, d->data_status, d->legacy_event_type,
                           d->length_data, &type) == BLM_RPT_OK)
        {
            deliver(&d->addr, d->rssi, type, d->data, (uint8_t)d->length_data,
                    gen);
        }
        else
        {
            __atomic_fetch_add(&s_ext_dropped, 1, __ATOMIC_RELAXED);
        }
    }
#endif
    else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE)
    {
        int reason = event->disc_complete.reason;

        if (reason == BLE_HS_EPREEMPTED && resume(gen))
        {
            return 0;
        }

        if (log_due(0))
        {
            ESP_LOGI(TAG, "scan for %s ended by the host (reason %d%s)",
                     s_owner, reason,
                     reason == BLE_HS_EPREEMPTED ? ", preempted" : "");
        }

        ended(gen);
    }

    return 0;
}

uint32_t ble_manager_scan_ext_dropped(void)
{
    return __atomic_load_n(&s_ext_dropped, __ATOMIC_RELAXED);
}

void blm_scan_host_reset(void)
{
    if (is_on() && log_due(1))
    {
        ESP_LOGI(TAG, "scan for %s ended: the host was reset", s_owner);
    }

    /* the host's procedures are gone with the reset: the scan with them */
    ended(blm_scan_word_gen(__atomic_load_n(&s_word, __ATOMIC_ACQUIRE)));
}

/* ---- start and stop ------------------------------------------------------ */

static blm_scan_verdict_t refuse(blm_scan_verdict_t v)
{
    s_why = blm_scan_sentence(v);
    return v;
}

/* NimBLE's answer to ble_gap_disc() as a verdict */
static blm_scan_verdict_t verdict_of(int rc)
{
    switch (rc)
    {
        case BLE_HS_ENOTSYNCED:
            return BLM_SCAN_E_NOT_READY;

        case BLE_HS_EALREADY:
            return BLM_SCAN_E_ALREADY;

        case BLE_HS_EBUSY:
            return BLM_SCAN_E_HOST_BUSY;

        case BLE_HS_ENOMEM:
        case BLE_HS_HCI_ERR(BLE_ERR_MEM_CAPACITY):
            return BLM_SCAN_E_NO_ACT;

        default:
            return BLM_SCAN_E_OTHER;
    }
}

esp_err_t ble_manager_scan_start(const char *owner,
                                 const ble_manager_scan_params_t *p,
                                 ble_manager_adv_cb_t cb, void *ctx)
{
    const blm_ram_cfg_t *ram = blm_ctrl_applied();
    ble_manager_scan_params_t r;
    char cur[BLE_MANAGER_SCAN_OWNER_LEN];

    if (s_lock == NULL || cb == NULL)
    {
        s_why = blm_scan_sentence(BLM_SCAN_E_OFF);
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    (void)ble_manager_scanning(cur, sizeof(cur));

    blm_scan_verdict_t v = blm_scan_check(ble_manager_is_running(), s_stopping,
                                          ram != NULL ? ram->scan_cache : 0,
                                          cur, owner, p, &r);

    if (v != BLM_SCAN_OK)
    {
        (void)refuse(v);
        (void)xSemaphoreGive(s_lock);
        return blm_scan_esp_err(v);
    }

    struct ble_gap_disc_params dp =
    {
        .itvl = blm_scan_units(r.interval_ms),
        .window = blm_scan_units(r.window_ms),
        .filter_policy = BLE_HCI_SCAN_FILT_NO_WL,
        .limited = 0,
        .passive = 1,
        .filter_duplicates = r.dup_filter ? 1 : 0,
    };
    size_t before = heap_caps_get_free_size(MALLOC_CAP_INTERNAL);

    s_dp = dp;                          /* for a resume (the old scan is over) */

    uint32_t w = blm_scan_word_start(__atomic_load_n(&s_word, __ATOMIC_ACQUIRE));

    strlcpy(s_owner, owner, sizeof(s_owner));
    s_ctx = ctx;
    __atomic_store_n(&s_cb, cb, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_word, w, __ATOMIC_RELEASE);

    /* the public address: a passive scan sends none */
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &dp, disc_event,
                          (void *)(uintptr_t)blm_scan_word_gen(w));

    if (rc != 0)
    {
        __atomic_store_n(&s_cb, NULL, __ATOMIC_SEQ_CST);
        __atomic_store_n(&s_word, blm_scan_word_stop(w), __ATOMIC_RELEASE);
        s_owner[0] = '\0';
        v = verdict_of(rc);
        ESP_LOGW(TAG, "scan for %s refused by the host (rc %d)", owner, rc);

        if (v == BLM_SCAN_E_OTHER)
        {
            blm_scan_other_sentence(rc, s_why_buf, sizeof(s_why_buf));
            s_why = s_why_buf;
        }
        else
        {
            (void)refuse(v);
        }

        (void)xSemaphoreGive(s_lock);
        return blm_scan_esp_err(v);
    }

    s_why = "";

    if (!s_cost_logged)
    {
        /* the controller's own cost of a scan, measured once (2026-12-28) */
        s_cost_logged = true;
        ESP_LOGI(TAG, "scan started for %s (%u/%u ms, %s duplicates): internal "
                 "free %u -> %u B", owner, (unsigned)r.interval_ms,
                 (unsigned)r.window_ms, r.dup_filter ? "filtered" : "all",
                 (unsigned)before,
                 (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    }
    else
    {
        ESP_LOGI(TAG, "scan started for %s (%u/%u ms, %s duplicates)", owner,
                 (unsigned)r.interval_ms, (unsigned)r.window_ms,
                 r.dup_filter ? "filtered" : "all");
    }

    (void)xSemaphoreGive(s_lock);
    blm_state_changed();
    return ESP_OK;
}

/* the callback pointer away, then wait out a report in flight. No limit:
   the callback only copies and wakes. Not on the host task (it would wait
   for itself): the caller checked */
static void barrier(void)
{
    __atomic_store_n(&s_cb, NULL, __ATOMIC_SEQ_CST);

    for (int ms = 0; __atomic_load_n(&s_in_cb, __ATOMIC_SEQ_CST) != 0; ms++)
    {
        vTaskDelay(1);

        if (ms > 0 && (ms % (1000 / portTICK_PERIOD_MS)) == 0)
        {
            ESP_LOGW(TAG, "a scan report callback has run for %d s: waiting",
                     ms * (int)portTICK_PERIOD_MS / 1000);
        }
    }
}

esp_err_t ble_manager_scan_stop(const char *owner)
{
    char cur[BLE_MANAGER_SCAN_OWNER_LEN];

    if (s_lock == NULL || owner == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (blm_gatt_on_host_task())
    {
        ESP_LOGE(TAG, "ble_manager_scan_stop() on the host task: refused");
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    (void)ble_manager_scanning(cur, sizeof(cur));

    if (cur[0] == '\0' || strcmp(cur, owner) != 0)
    {
        bool other = cur[0] != '\0';

        (void)xSemaphoreGive(s_lock);
        return other ? ESP_ERR_INVALID_STATE : ESP_OK;
    }

    /* its events are stale from now on (a new generation, off) */
    __atomic_store_n(&s_word, blm_scan_word_stop(
        __atomic_load_n(&s_word, __ATOMIC_ACQUIRE)), __ATOMIC_RELEASE);
    barrier();
    (void)ble_gap_disc_cancel();        /* BLE_HS_EALREADY: it had ended */
    s_owner[0] = '\0';
    (void)xSemaphoreGive(s_lock);
    ESP_LOGI(TAG, "scan stopped for %s", owner);
    blm_state_changed();
    return ESP_OK;
}

void blm_scan_stack_down(void)
{
    if (s_lock == NULL)
    {
        return;
    }

    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    s_stopping = true;                  /* starts are refused until the stack is up again */

    bool was_on = is_on();

    __atomic_store_n(&s_word, blm_scan_word_stop(
        __atomic_load_n(&s_word, __ATOMIC_ACQUIRE)), __ATOMIC_RELEASE);
    barrier();

    if (was_on)
    {
        static int64_t last;

        (void)ble_gap_disc_cancel();    /* the host still runs here */

        if (blm_scan_log_due(&last, esp_timer_get_time() / 1000))
        {
            ESP_LOGI(TAG, "scan of %s ended: Bluetooth goes off", s_owner);
        }
    }

    s_owner[0] = '\0';
    (void)xSemaphoreGive(s_lock);
}

void blm_scan_stack_up(void)
{
    if (s_lock != NULL)
    {
        (void)xSemaphoreTake(s_lock, portMAX_DELAY);
        s_stopping = false;
        (void)xSemaphoreGive(s_lock);
    }
}
