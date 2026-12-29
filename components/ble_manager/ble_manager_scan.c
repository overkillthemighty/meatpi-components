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
 */
#include <stdbool.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"

#include "ble_manager_ctrl.h"
#include "ble_manager_private.h"

static const char *TAG = "ble_manager";

#define BARRIER_WAIT_MS 100         /* a callback is short; this is a bound */

static SemaphoreHandle_t s_lock;    /* start and stop; never the host task */
static StaticSemaphore_t s_lock_buf;
static char s_owner[BLE_MANAGER_SCAN_OWNER_LEN];
static ble_manager_adv_cb_t s_cb;   /* NULL: reports are dropped           */
static void *s_ctx;
static bool s_on;                   /* a scan is running                   */
static uint32_t s_gen;              /* which scan: a stale complete event  */
static int s_in_cb;                 /* the host task is in the callback    */
static const char *s_why = "";
static bool s_cost_logged;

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

bool ble_manager_scanning(char *owner, size_t len)
{
    bool on = __atomic_load_n(&s_on, __ATOMIC_ACQUIRE);

    /* the owner's name is written under the lock before s_on is set and
       cleared after it goes: a copy taken while on is the owner's */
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

static void report(const struct ble_gap_disc_desc *d)
{
    ble_manager_adv_t adv;

    /* the barrier: in_cb first, then the callback pointer (stop does the
       opposite order, sequentially consistent on both sides) */
    __atomic_store_n(&s_in_cb, 1, __ATOMIC_SEQ_CST);

    ble_manager_adv_cb_t cb = __atomic_load_n(&s_cb, __ATOMIC_SEQ_CST);

    if (cb != NULL && d->length_data <= sizeof(adv.data))
    {
        for (int i = 0; i < 6; i++)
        {
            adv.addr[i] = d->addr.val[5 - i];   /* NimBLE is little endian */
        }

        adv.addr_type = d->addr.type;
        adv.rssi = d->rssi;
        adv.event_type = d->event_type;
        adv.len = d->length_data;
        memcpy(adv.data, d->data, d->length_data);
        cb(&adv, s_ctx);
    }

    __atomic_store_n(&s_in_cb, 0, __ATOMIC_SEQ_CST);
}

static int disc_event(struct ble_gap_event *event, void *arg)
{
    if (event->type == BLE_GAP_EVENT_DISC)
    {
        report(&event->disc);
    }
    else if (event->type == BLE_GAP_EVENT_DISC_COMPLETE &&
             (uint32_t)(uintptr_t)arg == __atomic_load_n(&s_gen, __ATOMIC_ACQUIRE))
    {
        /* the controller ended it (not our stop: that bumps the number) */
        __atomic_store_n(&s_cb, NULL, __ATOMIC_SEQ_CST);
        __atomic_store_n(&s_on, false, __ATOMIC_RELEASE);
        blm_state_changed();
    }

    return 0;
}

/* ---- start and stop ------------------------------------------------------ */

static blm_scan_verdict_t refuse(blm_scan_verdict_t v)
{
    s_why = blm_scan_sentence(v);
    return v;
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

    blm_scan_verdict_t v = blm_scan_check(ble_manager_is_running(),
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

    strlcpy(s_owner, owner, sizeof(s_owner));
    s_ctx = ctx;
    uint32_t gen = __atomic_add_fetch(&s_gen, 1, __ATOMIC_ACQ_REL);

    __atomic_store_n(&s_cb, cb, __ATOMIC_SEQ_CST);
    __atomic_store_n(&s_on, true, __ATOMIC_RELEASE);

    /* the public address: a passive scan sends none */
    int rc = ble_gap_disc(BLE_OWN_ADDR_PUBLIC, BLE_HS_FOREVER, &dp, disc_event,
                          (void *)(uintptr_t)gen);

    if (rc != 0)
    {
        __atomic_store_n(&s_cb, NULL, __ATOMIC_SEQ_CST);
        __atomic_store_n(&s_on, false, __ATOMIC_RELEASE);
        s_owner[0] = '\0';
        v = (rc == BLE_HS_ENOTSYNCED) ? BLM_SCAN_E_NOT_READY : BLM_SCAN_E_NO_ACT;
        ESP_LOGW(TAG, "scan for %s refused by the host (rc %d): %s", owner, rc,
                 blm_scan_sentence(v));
        (void)refuse(v);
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
        ESP_LOGI(TAG, "scan started for %s (%u/%u ms)", owner,
                 (unsigned)r.interval_ms, (unsigned)r.window_ms);
    }

    (void)xSemaphoreGive(s_lock);
    blm_state_changed();
    return ESP_OK;
}

/* the callback pointer away, then wait out a report in flight */
static void barrier(void)
{
    __atomic_store_n(&s_cb, NULL, __ATOMIC_SEQ_CST);

    for (int ms = 0; ms < BARRIER_WAIT_MS &&
                     __atomic_load_n(&s_in_cb, __ATOMIC_SEQ_CST) != 0; ms++)
    {
        vTaskDelay(1);
    }
}

esp_err_t ble_manager_scan_stop(const char *owner)
{
    char cur[BLE_MANAGER_SCAN_OWNER_LEN];

    if (s_lock == NULL || owner == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    (void)xSemaphoreTake(s_lock, portMAX_DELAY);
    (void)ble_manager_scanning(cur, sizeof(cur));

    if (cur[0] == '\0' || strcmp(cur, owner) != 0)
    {
        bool other = cur[0] != '\0';

        (void)xSemaphoreGive(s_lock);
        return other ? ESP_ERR_INVALID_STATE : ESP_OK;
    }

    __atomic_add_fetch(&s_gen, 1, __ATOMIC_ACQ_REL);    /* its events are stale */
    barrier();
    (void)ble_gap_disc_cancel();        /* BLE_HS_EALREADY: it had ended */
    __atomic_store_n(&s_on, false, __ATOMIC_RELEASE);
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
    __atomic_add_fetch(&s_gen, 1, __ATOMIC_ACQ_REL);
    barrier();

    if (__atomic_load_n(&s_on, __ATOMIC_ACQUIRE))
    {
        (void)ble_gap_disc_cancel();    /* the host still runs here */
        ESP_LOGI(TAG, "scan of %s ended: Bluetooth goes off", s_owner);
    }

    __atomic_store_n(&s_on, false, __ATOMIC_RELEASE);
    s_owner[0] = '\0';
    (void)xSemaphoreGive(s_lock);
}
