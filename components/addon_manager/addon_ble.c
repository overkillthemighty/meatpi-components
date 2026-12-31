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
 * @file addon_ble.c
 * @brief The Bluetooth scan of the add-ons and the link state's deliveries
 *        (permissions `ble.state`, `ble.scan`; the binding is
 *        addon_bind_ble.c, the pure parts addon_ble_parse.c,
 *        addon_ble_core.c and addon_ble_share_core.c, what an add-on is
 *        shown addon_ble_push.c). 2026-12-28.
 *
 * Add-ons share one scan (v1.1). The firmware has one owner of ble_manager's
 * arbiter, "addons", and each add-on that calls ble.scan is a subscription
 * (up to ADDON_BLE_SUBS_MAX) with its own filter, table, rate and counts.
 * The controller scan is the union of the subscriptions (addon_ble_share_
 * core.c): a join or a leave that changes the merged parameters stops it
 * and starts it again.
 *
 * The NimBLE host task calls on_adv() per report: parse once, then for
 * every subscription the filter, and a short spin-locked put into its PSRAM
 * table, a wake of addon_run; it never waits for an add-on. addon_run takes
 * at most `max_rate` reports a second of each table and calls the add-on's
 * handler, charged to its CPU share like any callback.
 *
 * A subscription ends when the add-on asks, stops, crashes, is disabled or
 * uninstalled, at sleep (addon_manager_stop), and all of them end when
 * Bluetooth goes off, a firmware owner takes the arbiter or a restart
 * fails (the add-ons are told through on_state). A table is freed after
 * the host task has let go of it (a busy count taken under ble_mux, waited
 * out by addon_run), and the controller scan's barrier is
 * ble_manager_scan_stop(). Handlers that raise are counted and logged; the
 * add-on goes on.
 *
 * 2026-12-31: the device picker (addon_ble_pick.c) joins the same controller
 * scan as one more request (s_pick), not as a subscription: it has the
 * priority (a continuous scan while it runs), on_adv() offers it each report
 * first, and its join and leave run on addon_run beside ctl_start/ctl_stop.
 */
#include "addon_ble.h"
#include "addon_ble_conn.h"
#include "addon_ble_pick.h"
#include "addon_ble_private.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "berry.h"
#include "ble_manager.h"

static const char *TAG = "addon_manager";

/* not an identifier: no add-on can name it */
const char ADDON_BLE_MAP[] = ".addon ble";          /* state, adv */

#define OWNER           "addons"    /* the one owner of the arbiter        */
#define NOTE_GAP_MS     10000       /* W lines of one add-on: this apart    */
#define ALL_SLOTS       ((1u << ADDON_MAX) - 1u)

/* the subscriptions, by slot (addon_ble_private.h): written by addon_run
   under ble_mux, read by the host task under it */
scan_t *ble_sub[ADDON_MAX];
portMUX_TYPE ble_mux = portMUX_INITIALIZER_UNLOCKED;
static unsigned s_nsubs;                    /* subscriptions now           */
static bool s_ctl;                          /* our controller scan runs    */
static bool s_pick;                         /* the device picker's request is in
                                               the merge (2026-12-31, addon_run) */
static addon_ble_sp_t s_cur;                /* its parameters              */
static uint32_t s_ctl_gen;                  /* +1 whenever we start the controller scan */
static bool s_ctl_dup;                      /* its duplicate filter, for the
                                               host task                   */

/* small flags and counters, by slot */
bool ble_posted;                       /* a wake waits                */
bool ble_recon;                        /* look at the scan again      */
uint32_t ble_dirty;                    /* slots owed an on_state      */
bool ble_has_state[ADDON_MAX];
int64_t ble_state_ms[ADDON_MAX];
static int64_t s_note_ms[ADDON_MAX][ADDON_NOTE_KINDS];   /* by addon_note_kind_t */
uint32_t ble_reports[ADDON_MAX];
static uint32_t s_dropped[ADDON_MAX];
uint32_t ble_errors[ADDON_MAX];

/* ---- the host task's side: never blocks ------------------------------------ */

static char s_why[160];                     /* a refusal's sentence, kept whole */

static void post(void)
{
    if (!__atomic_exchange_n(&ble_posted, true, __ATOMIC_ACQ_REL))
    {
        addon_wake();
    }
}

/* one subscription's share of a report */
static void to_sub(scan_t *sc, const addon_ad_t *ad, const ble_manager_adv_t *a,
                   bool ctl_dup, uint32_t epoch)
{
    addon_ble_rep_t rep;

    if (!addon_ble_match(&sc->f, ad, a->data, a->rssi))
    {
        return;                         /* filtered before the table */
    }

    /* each address once per controller scan (on this build the scan
       restarts by itself every few seconds), from software when the
       controller's filter is off because another add-on wants every
       report; a new scan empties the set */
    if (addon_ble_sw_dup(sc->sp.dup_filter, ctl_dup))
    {
        (void)addon_seen_epoch(&sc->seen, epoch);

        if (!addon_seen_add(&sc->seen, a->addr, a->addr_type))
        {
            return;
        }
    }

    memcpy(rep.addr, a->addr, 6);
    rep.addr_type = a->addr_type;
    rep.rssi = a->rssi;
    rep.event_type = a->event_type;
    rep.len = (a->len <= ADDON_AD_MAX) ? a->len : ADDON_AD_MAX;
    memcpy(rep.data, a->data, rep.len);

    portENTER_CRITICAL(&ble_mux);

    addon_bq_put_t r = addon_bq_put(&sc->q, &rep);

    portEXIT_CRITICAL(&ble_mux);

    if (r == ADDON_BQ_FULL)
    {
        __atomic_fetch_add(&s_dropped[sc->slot], 1, __ATOMIC_RELAXED);
    }
    else
    {
        post();
    }
}

static void on_adv(const ble_manager_adv_t *a, void *ctx)
{
    scan_t *snap[ADDON_BLE_SUBS_MAX];
    unsigned n = 0;
    addon_ad_t ad;
    bool parsed = false;

    (void)ctx;

    /* 2026-12-31: the device picker is offered each report first (a person is
       waiting, it is rare): small bounded work under ble_mux in the picker */
    if (addon_pick_active())
    {
        addon_ad_parse(a->data, a->len, &ad);
        parsed = true;
        addon_pick_offer(a->addr, a->addr_type, a->rssi, a->data, &ad);
    }

    /* the subscriptions as they are now, each held (busy) until we are done
       with it: addon_run frees a table only when its count is 0 */
    portENTER_CRITICAL(&ble_mux);

    for (size_t i = 0; i < ADDON_MAX && n < ADDON_BLE_SUBS_MAX; i++)
    {
        if (ble_sub[i] != NULL)
        {
            ble_sub[i]->busy++;
            snap[n++] = ble_sub[i];
        }
    }

    portEXIT_CRITICAL(&ble_mux);

    if (n == 0)
    {
        return;
    }

    if (!parsed)
    {
        addon_ad_parse(a->data, a->len, &ad);    /* once, for all of them */
    }

    bool ctl_dup = __atomic_load_n(&s_ctl_dup, __ATOMIC_ACQUIRE);
    uint32_t epoch = __atomic_load_n(&s_ctl_gen, __ATOMIC_ACQUIRE) +
                     ble_manager_scan_restarts();

    for (unsigned k = 0; k < n; k++)
    {
        to_sub(snap[k], &ad, a, ctl_dup, epoch);
    }

    portENTER_CRITICAL(&ble_mux);

    for (unsigned k = 0; k < n; k++)
    {
        snap[k]->busy--;
    }

    portEXIT_CRITICAL(&ble_mux);
}

/* ble_manager's hint: link, secured, Bluetooth on or off, a scan begun or
   ended. Every add-on that listens is owed one call (coalesced to 100 ms) */
static void on_state_hint(void)
{
    __atomic_fetch_or(&ble_dirty, ALL_SLOTS, __ATOMIC_RELEASE);
    __atomic_store_n(&ble_recon, true, __ATOMIC_RELEASE);
    addon_wake();
}

/* GET /api/ble: who shares the scan (the HTTP task) */
static size_t scan_users(char (*ids)[BLE_MANAGER_SCAN_USER_LEN], size_t max)
{
    size_t n = 0;

    for (size_t i = 0; i < ADDON_MAX && n < max; i++)
    {
        bool on = __atomic_load_n(&ble_sub[i], __ATOMIC_ACQUIRE) != NULL;

        if (on && i < addon_slot_count())
        {
            snprintf(ids[n++], BLE_MANAGER_SCAN_USER_LEN, "%s",
                     addon_slot((uint8_t)i)->man.id);
        }
    }

    return n;
}

void addon_ble_start_listening(void)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        if (addon_perm_ble_state_ok(&addon_slot((uint8_t)i)->man.perms))
        {
            ble_manager_set_state_cb(on_state_hint);
            ble_manager_set_scan_users_cb(scan_users);
            return;
        }
    }
}

/* ---- the scan -------------------------------------------------------------------- */

void addon_ble_note(addon_slot_t *s, addon_note_kind_t kind, const char *fmt,
                    ...)
{
    char line[ADDON_WARN_LINE];
    va_list ap;
    uint8_t i = addon_slot_index(s);
    int64_t now = addon_now_ms();

    if (s_note_ms[i][kind] != 0 && now - s_note_ms[i][kind] < NOTE_GAP_MS)
    {
        return;
    }

    s_note_ms[i][kind] = now;
    va_start(ap, fmt);
    vsnprintf(line, sizeof(line), fmt, ap);
    va_end(ap);
    addon_warn(s, "%s", line);
}

/* the controller scan with @p p (addon_run); the arbiter's error, or ESP_OK */
static esp_err_t ctl_start(const addon_ble_sp_t *p)
{
    ble_manager_scan_params_t bp =
    {
        .interval_ms = p->interval_ms,
        .window_ms = p->window_ms,
        .active = false,
        .dup_filter = p->dup_filter,
    };

    __atomic_store_n(&s_ctl_dup, p->dup_filter, __ATOMIC_RELEASE);
    __atomic_fetch_add(&s_ctl_gen, 1, __ATOMIC_RELEASE);   /* a new scan: new sets */

    int64_t t0 = esp_timer_get_time();
    esp_err_t err = ble_manager_scan_start(OWNER, &bp, on_adv, NULL);

    addon_vm_io(esp_timer_get_time() - t0);
    s_ctl = (err == ESP_OK);

    if (s_ctl)
    {
        s_cur = *p;
    }

    return err;
}

/* its barrier: when it returns no report is in flight */
static void ctl_stop(void)
{
    int64_t t0 = esp_timer_get_time();

    (void)ble_manager_scan_stop(OWNER);
    addon_vm_io(esp_timer_get_time() - t0);
    s_ctl = false;
}

/* the resolved requests of the subscriptions, the device picker's when it
   joined (2026-12-31), and @p extra (may be NULL): ADDON_BLE_REQ_MAX at most */
static size_t gather(addon_ble_sp_t *out, const addon_ble_sp_t *extra)
{
    size_t n = 0;

    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        if (ble_sub[i] != NULL)
        {
            out[n++] = ble_sub[i]->sp;
        }
    }

    if (s_pick)
    {
        addon_pick_scan_params(&out[n++]);
    }

    if (extra != NULL)
    {
        out[n++] = *extra;
    }

    return n;
}

/* take @p sc out of the host task's view and wait until it has let go */
static void unpublish(scan_t *sc)
{
    portENTER_CRITICAL(&ble_mux);
    ble_sub[sc->slot] = NULL;
    portEXIT_CRITICAL(&ble_mux);

    for (;;)
    {
        portENTER_CRITICAL(&ble_mux);

        uint32_t busy = sc->busy;

        portEXIT_CRITICAL(&ble_mux);

        if (busy == 0)
        {
            break;
        }

        vTaskDelay(1);                  /* addon_run waits, the host task never */
    }

    __atomic_store_n(&s_nsubs, s_nsubs - 1, __ATOMIC_RELEASE);
}

static void publish(scan_t *sc)
{
    portENTER_CRITICAL(&ble_mux);
    ble_sub[sc->slot] = sc;
    portEXIT_CRITICAL(&ble_mux);
    __atomic_store_n(&s_nsubs, s_nsubs + 1, __ATOMIC_RELEASE);
}

static void release(scan_t *sc)
{
    addon_mem_account(&addon_slot(sc->slot)->mem, sizeof(scan_t), 0);
    heap_caps_free(sc);
}

/* every subscription ends (the arbiter's scan is gone or could not be put
   back): the add-ons are told through on_state */
static void end_all(const char *why)
{
    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        scan_t *sc = ble_sub[i];

        if (sc != NULL)
        {
            unpublish(sc);
            release(sc);
        }
    }

    if (s_ctl)
    {
        ctl_stop();
    }

    if (s_pick)
    {
        s_pick = false;
        addon_pick_scan_ended(ADDON_PICK_ERR_ENDED);
    }

    ESP_LOGI(TAG, "the shared Bluetooth scan has ended: %s", why);
    on_state_hint();
}

/* a scan that Bluetooth ended behind the add-ons' back */
void addon_ble_reconcile(void)
{
    char cur[BLE_MANAGER_SCAN_OWNER_LEN];

    if ((s_nsubs != 0 || s_pick) &&
        !addon_ble_scan_alive(ble_manager_scanning(cur, sizeof(cur)), cur, OWNER))
    {
        end_all("Bluetooth ended it");
    }
}

/* the controller follows the subscriptions after a leave (addon_run) */
static void follow(void)
{
    addon_ble_sp_t subs[ADDON_BLE_REQ_MAX], want;
    size_t n = gather(subs, NULL);
    addon_ble_ctl_t act = addon_ble_ctl_plan(s_ctl, &s_cur, subs, n, &want);

    if (act == ADDON_BLE_CTL_STOP)
    {
        ctl_stop();
    }
    else if (act == ADDON_BLE_CTL_RESTART)
    {
        ctl_stop();

        if (ctl_start(&want) != ESP_OK)
        {
            end_all("it could not be restarted");
        }
    }
}

const char *addon_ble_start(addon_slot_t *s, const addon_ble_scan_cfg_t *c)
{
    uint8_t i = addon_slot_index(s);

    addon_ble_reconcile();

    const char *no = addon_ble_join_check(s_nsubs, ble_sub[i] != NULL);

    if (no != NULL)
    {
        return no;
    }

    if (!addon_mem_admit(&s->mem, sizeof(scan_t)))
    {
        return "no memory for the scan";
    }

    scan_t *sc = heap_caps_calloc(1, sizeof(scan_t), MALLOC_CAP_SPIRAM);

    if (sc == NULL)
    {
        return "no memory for the scan";
    }

    addon_ble_sp_t req = { c->interval_ms, c->window_ms, c->dup_filter };

    addon_bq_reset(&sc->q);
    addon_seen_reset(&sc->seen);
    addon_ble_sp_resolve(&req, &sc->sp);
    sc->f = c->filter;
    sc->max_rate = c->max_rate;
    sc->slot = i;

    addon_ble_sp_t subs[ADDON_BLE_REQ_MAX], want;
    size_t n = gather(subs, &sc->sp);
    addon_ble_ctl_t act = addon_ble_ctl_plan(s_ctl, &s_cur, subs, n, &want);
    addon_ble_sp_t old = s_cur;
    bool was = s_ctl;

    if (act == ADDON_BLE_CTL_RESTART)
    {
        ctl_stop();                     /* the barrier, then the new ones */
    }

    publish(sc);                        /* reports of the new scan find it */

    if (act == ADDON_BLE_CTL_START || act == ADDON_BLE_CTL_RESTART)
    {
        esp_err_t err = ctl_start(&want);

        if (err != ESP_OK)
        {
            /* the arbiter's sentence is in its buffer, which the put-back
               below may write again */
            snprintf(s_why, sizeof(s_why), "%s", ble_manager_scan_error());
            unpublish(sc);
            heap_caps_free(sc);     /* never charged: no account here */

            /* a join that changed the scan put it back as it was */
            bool back = was && ctl_start(&old) == ESP_OK;

            if (addon_ble_join_failed(was, back) == ADDON_BLE_FAIL_END_ALL)
            {
                end_all("it could not be put back");
            }

            return s_why;
        }
    }

    addon_mem_account(&s->mem, 0, sizeof(scan_t));
    ble_reports[i] = 0;
    s_dropped[i] = 0;
    ble_errors[i] = 0;                  /* the counts are of its last scan */
    return NULL;
}

bool addon_ble_stop(addon_slot_t *s)
{
    scan_t *sc = ble_sub[addon_slot_index(s)];

    if (sc == NULL)
    {
        return false;
    }

    unpublish(sc);
    follow();                           /* the controller's barrier is here */
    release(sc);
    return true;
}

void addon_ble_stopped(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);

    ble_has_state[i] = false;
    __atomic_fetch_and(&ble_dirty, ~(1u << i), __ATOMIC_ACQ_REL);
    addon_ble_conn_stopped(s);          /* 2026-12-30: its link, before its VM goes */

    if (ble_sub[i] != NULL)
    {
        (void)addon_ble_stop(s);        /* nothing called: its VM goes */
        ESP_LOGI(TAG, "%s: its Bluetooth scan is ended", s->man.id);
    }
}

/* ---- the device picker's side of the scan (2026-12-31, addon_run) --------------- */

const char *addon_ble_pick_join(void)
{
    addon_ble_sp_t subs[ADDON_BLE_REQ_MAX], want, req;

    addon_ble_reconcile();
    addon_pick_scan_params(&req);

    size_t n = gather(subs, &req);
    addon_ble_ctl_t act = addon_ble_ctl_plan(s_ctl, &s_cur, subs, n, &want);
    addon_ble_sp_t old = s_cur;
    bool was = s_ctl;

    if (act == ADDON_BLE_CTL_RESTART)
    {
        ctl_stop();                     /* the barrier, then the new ones */
    }

    s_pick = true;                      /* its reports find the picker */

    if (act == ADDON_BLE_CTL_START || act == ADDON_BLE_CTL_RESTART)
    {
        esp_err_t err = ctl_start(&want);

        if (err != ESP_OK)
        {
            snprintf(s_why, sizeof(s_why), "%s", ble_manager_scan_error());
            s_pick = false;

            bool back = was && ctl_start(&old) == ESP_OK;

            if (addon_ble_join_failed(was, back) == ADDON_BLE_FAIL_END_ALL)
            {
                end_all("it could not be put back");
            }

            return s_why;
        }
    }

    return NULL;
}

void addon_ble_pick_leave(void)
{
    if (s_pick)
    {
        s_pick = false;
        follow();                       /* the add-ons' own merge again */
    }
}

bool addon_ble_pick_joined(void)
{
    return s_pick;
}

bool addon_ble_scanning(uint8_t slot)
{
    return __atomic_load_n(&ble_sub[slot], __ATOMIC_ACQUIRE) != NULL;
}

unsigned addon_ble_scanners(void)
{
    return __atomic_load_n(&s_nsubs, __ATOMIC_ACQUIRE);
}

void addon_ble_info(uint8_t slot, bool *scanning, uint32_t *reports,
                    uint32_t *dropped, uint32_t *errors)
{
    *scanning = addon_ble_scanning(slot);
    *reports = __atomic_load_n(&ble_reports[slot], __ATOMIC_RELAXED);
    *dropped = __atomic_load_n(&s_dropped[slot], __ATOMIC_RELAXED);
    *errors = __atomic_load_n(&ble_errors[slot], __ATOMIC_RELAXED);
}
