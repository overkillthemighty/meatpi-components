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
static int s_in_cb;                 /* in a callback or a restart (a count) */
static char s_why_buf[64];
static const char *s_why = "";
static bool s_cost_logged;
static uint32_t s_ext_dropped;      /* extended reports not given (2026-12-28) */
static struct ble_gap_disc_params s_dp;     /* what a restart starts again with */
static esp_timer_handle_t s_rs_timer;       /* a restart, off the host's callback */
static uint32_t s_rs_gen;           /* the generation the restart is for    */
static uint32_t s_started_ms;       /* when the scan last (re)started       */
static uint32_t s_quick;            /* ends in a row under 1 s after a start */
static uint32_t s_restarts;         /* since boot, for the log line         */
static uint32_t s_resets;           /* host resets under a scan, since boot */
static bool s_rs_after_sync;        /* a restart waits for the host's sync  */

static int disc_event(struct ble_gap_event *event, void *arg);
static void restart_cb(void *arg);

void blm_scan_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    if (s_rs_timer == NULL)
    {
        const esp_timer_create_args_t a = { .callback = restart_cb,
                                            .name = "blm_scan_rs" };

        if (esp_timer_create(&a, &s_rs_timer) != ESP_OK)
        {
            s_rs_timer = NULL;          /* an end then ends the scan */
        }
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
    __atomic_fetch_add(&s_in_cb, 1, __ATOMIC_SEQ_CST);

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

    __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);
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

/* a log line of @p kind (0 host ended it, 1 host reset, 2 restarted), one
   in 10 s */
static bool log_due(int kind)
{
    static int64_t last[3];

    return blm_scan_log_due(&last[kind], esp_timer_get_time() / 1000);
}

static uint32_t now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/* the restart waits for the host's sync (blm_scan_host_synced). If the
   sync came between the caller's look and the flag, it is armed here */
static void wait_for_sync(void)
{
    __atomic_store_n(&s_rs_after_sync, true, __ATOMIC_SEQ_CST);

    if (ble_hs_synced() &&
        __atomic_exchange_n(&s_rs_after_sync, false, __ATOMIC_ACQ_REL))
    {
        (void)esp_timer_start_once(s_rs_timer, 20 * 1000);
    }
}

/* a host reset under scan @p gen (the host task): the owner keeps it. Said
   and counted once per wait, whether the end or on_reset comes first */
static void pause_for_reset(uint32_t gen)
{
    __atomic_store_n(&s_rs_gen, gen, __ATOMIC_RELEASE);

    if (!__atomic_exchange_n(&s_rs_after_sync, true, __ATOMIC_ACQ_REL))
    {
        s_resets++;

        if (log_due(1))
        {
            ESP_LOGI(TAG, "scan for %s paused: the host was reset (%u since "
                     "boot); it starts again after the reset", s_owner,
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
   The esp_timer task runs it; the count in s_in_cb keeps a stop's barrier
   waiting while it runs, and a stop that comes first leaves another
   generation, which it then ignores */
static void restart_cb(void *arg)
{
    uint32_t gen = __atomic_load_n(&s_rs_gen, __ATOMIC_ACQUIRE);
    bool ok = false;
    bool mine = false;

    (void)arg;
    __atomic_fetch_add(&s_in_cb, 1, __ATOMIC_SEQ_CST);

    /* s_cb too: a stop clears it (seq_cst) before its barrier reads the
       count, so either the barrier waits for this or this sees NULL */
    if (__atomic_load_n(&s_cb, __ATOMIC_SEQ_CST) != NULL &&
        blm_scan_word_accepts(__atomic_load_n(&s_word, __ATOMIC_SEQ_CST), gen))
    {
        if (!ble_hs_synced())
        {
            /* the host is being reset: its sync starts the scan again */
            wait_for_sync();
            __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        mine = true;

        int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &s_dp,
                              disc_event, (void *)(uintptr_t)gen);
        /* EALREADY: a restart before this one started it (the timer and
           the sync both armed one); only this generation's scan runs */
        bool already = (rc == BLE_HS_EALREADY);

        ok = (rc == 0 || already);

        if (rc == BLE_HS_ETIMEOUT_HCI || rc == BLE_HS_ECONTROLLER)
        {
            /* the controller did not answer: NimBLE has queued a host
               reset (ble_hs_hci_cmd_tx), still synced now. Its sync starts
               the scan again; no timer, or it would fail the same way */
            __atomic_store_n(&s_rs_after_sync, true, __ATOMIC_SEQ_CST);
            __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        if (!ok && !ble_hs_synced())
        {
            /* a reset began meanwhile: its sync starts it again */
            wait_for_sync();
            __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        /* a wait for the sync is left alone: a reset right after this
           start sets it, and a duplicate restart is EALREADY */
        if (already)
        {
            __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);
            return;
        }

        if (ok && !blm_scan_word_accepts(__atomic_load_n(&s_word,
                                                         __ATOMIC_SEQ_CST), gen))
        {
            /* ended meanwhile (a host reset): no scan may outlive its owner */
            (void)ble_gap_disc_cancel();
            ok = false;
            mine = false;
        }

        if (ok)
        {
            __atomic_store_n(&s_started_ms, now_ms(), __ATOMIC_RELEASE);
            s_restarts++;
        }

        if (!ok || log_due(2))
        {
            ESP_LOGI(TAG, "scan for %s %s (%u restarts since boot)", s_owner,
                     ok ? "started again" : "could not be started again",
                     (unsigned)s_restarts);
        }
    }

    __atomic_fetch_sub(&s_in_cb, 1, __ATOMIC_SEQ_CST);

    if (mine && !ok)
    {
        ended(gen);
    }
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
        uint32_t ran_ms = now_ms() - __atomic_load_n(&s_started_ms,
                                                     __ATOMIC_ACQUIRE);
        bool again = s_rs_timer != NULL &&
            blm_scan_word_accepts(__atomic_load_n(&s_word, __ATOMIC_SEQ_CST), gen);

        if (again && !ble_hs_synced())
        {
            /* a host reset: it is unsynced before it completes the scan,
               and on_reset comes after (or never, for reason 0) */
            pause_for_reset(gen);
            return 0;
        }

        uint32_t delay = again ? blm_scan_restart_delay(&s_quick, ran_ms) : 0;

        if (log_due(0))
        {
            ESP_LOGI(TAG, "scan for %s ended by the host after %u ms (reason "
                     "%d%s)%s", s_owner, (unsigned)ran_ms, reason,
                     reason == BLE_HS_EPREEMPTED ? ", preempted" : "",
                     again ? ": starting it again" : "");
        }

        if (again)
        {
            __atomic_store_n(&s_rs_gen, gen, __ATOMIC_RELEASE);

            /* a restart already pending (ESP_ERR_INVALID_STATE) does it */
            esp_err_t e = esp_timer_start_once(s_rs_timer, (uint64_t)delay * 1000);

            if (e == ESP_OK || e == ESP_ERR_INVALID_STATE)
            {
                return 0;
            }
        }

        ended(gen);
    }

    return 0;
}

uint32_t ble_manager_scan_restarts(void)
{
    return __atomic_load_n(&s_restarts, __ATOMIC_RELAXED);
}

uint32_t ble_manager_scan_ext_dropped(void)
{
    return __atomic_load_n(&s_ext_dropped, __ATOMIC_RELAXED);
}

void blm_scan_host_reset(void)
{
    uint32_t w = __atomic_load_n(&s_word, __ATOMIC_ACQUIRE);

    if (!blm_scan_word_on(w))
    {
        return;
    }

    if (s_rs_timer != NULL)
    {
        /* the owner keeps its scan: the host's sync starts it again */
        pause_for_reset(blm_scan_word_gen(w));
        return;
    }

    if (log_due(1))
    {
        ESP_LOGI(TAG, "scan for %s ended: the host was reset", s_owner);
    }

    ended(blm_scan_word_gen(w));
}

void blm_scan_host_synced(void)
{
    if (!__atomic_exchange_n(&s_rs_after_sync, false, __ATOMIC_ACQ_REL))
    {
        return;
    }

    uint32_t gen = __atomic_load_n(&s_rs_gen, __ATOMIC_ACQUIRE);

    if (!blm_scan_word_accepts(__atomic_load_n(&s_word, __ATOMIC_SEQ_CST), gen))
    {
        return;                         /* stopped meanwhile */
    }

    /* a restart already pending (ESP_ERR_INVALID_STATE) does it */
    esp_err_t e = esp_timer_start_once(s_rs_timer, 20 * 1000);

    if (e != ESP_OK && e != ESP_ERR_INVALID_STATE)
    {
        ended(gen);
    }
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

    s_dp = dp;                          /* for a restart (the old scan is over) */

    uint32_t w = blm_scan_word_start(__atomic_load_n(&s_word, __ATOMIC_ACQUIRE));

    strlcpy(s_owner, owner, sizeof(s_owner));
    s_ctx = ctx;
    __atomic_store_n(&s_rs_after_sync, false, __ATOMIC_SEQ_CST);  /* a stale wait */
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
    __atomic_store_n(&s_started_ms, now_ms(), __ATOMIC_RELEASE);
    s_quick = 0;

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
        __atomic_load_n(&s_word, __ATOMIC_ACQUIRE)), __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_rs_after_sync, false, __ATOMIC_RELEASE);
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
        __atomic_load_n(&s_word, __ATOMIC_ACQUIRE)), __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_rs_after_sync, false, __ATOMIC_RELEASE);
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
