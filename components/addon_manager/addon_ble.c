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
 * @brief The Bluetooth scan of an add-on and the link state's deliveries
 *        (permissions `ble.state`, `ble.scan`; the binding is
 *        addon_bind_ble.c, the pure parts addon_ble_parse.c and
 *        addon_ble_core.c). 2026-12-28.
 *
 * One scan at a time, for the whole firmware, owned by ble_manager's
 * arbiter as "addon:<id>". The NimBLE host task calls on_adv() per report:
 * parse, filter, a short spin-locked put into a PSRAM table, a wake of
 * addon_run; it never waits for the add-on. addon_run takes at most
 * `max_rate` reports a second out of the table and calls the add-on's
 * handler, charged to its CPU share like any callback.
 *
 * The scan ends when the add-on asks, stops, crashes, is disabled or
 * uninstalled, at sleep (addon_manager_stop), and when Bluetooth goes off
 * (ble_manager ends it and tells us through its state hint): the table is
 * freed after ble_manager_scan_stop(), whose barrier means no report is
 * in flight. Handlers that raise are counted and logged; the add-on goes
 * on.
 */
#include "addon_ble.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "berry.h"
#include "ble_manager.h"

static const char *TAG = "addon_manager";

/* not an identifier: no add-on can name it */
const char ADDON_BLE_MAP[] = ".addon ble";          /* state, adv */

#define DELIVERIES      8           /* reports a pass of addon_run at most  */
#define NOTE_GAP_MS     10000       /* W lines of one add-on: this apart    */
#define ALL_SLOTS       ((1u << ADDON_MAX) - 1u)

typedef struct
{
    addon_bq_t         q;           /* the host task puts, addon_run takes  */
    addon_ble_filter_t f;
    uint8_t            max_rate;
    uint8_t            slot;
} scan_t;

typedef struct
{
    const addon_ble_rep_t *rep;     /* NULL: an on_state call              */
} call_t;

/* the scan: addon_run's, but for the table (under s_mux) and the counters */
static scan_t *s_sc EXT_RAM_BSS_ATTR;
static char s_name[BLE_MANAGER_SCAN_OWNER_LEN] EXT_RAM_BSS_ATTR;
static addon_brate_t s_rate EXT_RAM_BSS_ATTR;
static uint8_t s_owner;                     /* slot + 1, 0: none           */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* small flags and counters, by slot */
static bool s_posted;                       /* a wake waits                */
static bool s_recon;                        /* look at the scan again      */
static uint32_t s_dirty;                    /* slots owed an on_state      */
static bool s_has_state[ADDON_MAX];
static int64_t s_state_ms[ADDON_MAX];
static int64_t s_note_ms[ADDON_MAX][2];   /* by addon_note_kind_t */
static uint32_t s_reports[ADDON_MAX];
static uint32_t s_dropped[ADDON_MAX];
static uint32_t s_errors[ADDON_MAX];

/* ---- the host task's side: never blocks ------------------------------------ */

static void post(void)
{
    if (!__atomic_exchange_n(&s_posted, true, __ATOMIC_ACQ_REL))
    {
        addon_wake();
    }
}

static void on_adv(const ble_manager_adv_t *a, void *ctx)
{
    scan_t *sc = ctx;
    addon_ad_t ad;
    addon_ble_rep_t rep;

    addon_ad_parse(a->data, a->len, &ad);

    if (!addon_ble_match(&sc->f, &ad, a->data, a->rssi))
    {
        return;                         /* filtered before the table */
    }

    memcpy(rep.addr, a->addr, 6);
    rep.addr_type = a->addr_type;
    rep.rssi = a->rssi;
    rep.event_type = a->event_type;
    rep.len = (a->len <= ADDON_AD_MAX) ? a->len : ADDON_AD_MAX;
    memcpy(rep.data, a->data, rep.len);

    portENTER_CRITICAL(&s_mux);

    addon_bq_put_t r = addon_bq_put(&sc->q, &rep);

    portEXIT_CRITICAL(&s_mux);

    if (r == ADDON_BQ_FULL)
    {
        __atomic_fetch_add(&s_dropped[sc->slot], 1, __ATOMIC_RELAXED);
    }
    else
    {
        post();
    }
}

/* ble_manager's hint: link, secured, Bluetooth on or off, a scan begun or
   ended. Every add-on that listens is owed one call (coalesced to 100 ms) */
static void on_state_hint(void)
{
    __atomic_fetch_or(&s_dirty, ALL_SLOTS, __ATOMIC_RELEASE);
    __atomic_store_n(&s_recon, true, __ATOMIC_RELEASE);
    addon_wake();
}

void addon_ble_start_listening(void)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        if (addon_perm_ble_state_ok(&addon_slot((uint8_t)i)->man.perms))
        {
            ble_manager_set_state_cb(on_state_hint);
            return;
        }
    }
}

/* ---- the scan ------------------------------------------------------------------- */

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

/* the arbiter's scan ended and the table freed (addon_run) */
static void drop_scan(void)
{
    addon_slot_t *s = addon_slot(s_owner - 1);
    scan_t *sc = s_sc;
    int64_t t0 = esp_timer_get_time();

    (void)ble_manager_scan_stop(s_name);    /* its barrier: no report in flight */
    addon_vm_io(esp_timer_get_time() - t0);
    s_sc = NULL;
    s_owner = 0;
    heap_caps_free(sc);
    addon_mem_account(&s->mem, sizeof(scan_t), 0);
}

/* a scan that Bluetooth ended behind the add-on's back */
static void reconcile(void)
{
    char cur[BLE_MANAGER_SCAN_OWNER_LEN];

    if (s_sc != NULL &&
        !addon_ble_scan_alive(ble_manager_scanning(cur, sizeof(cur)), cur,
                              s_name))
    {
        ESP_LOGI(TAG, "%s: its Bluetooth scan has ended", s_name + 6);
        drop_scan();
    }
}

const char *addon_ble_start(addon_slot_t *s, const addon_ble_scan_cfg_t *c)
{
    uint8_t i = addon_slot_index(s);

    reconcile();

    if (s_sc != NULL)
    {
        return (s_owner == i + 1) ? "this add-on is scanning already"
               : "another add-on is scanning: one Bluetooth scan at a time";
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

    ble_manager_scan_params_t p =
    {
        .interval_ms = c->interval_ms,
        .window_ms = c->window_ms,
        .active = false,
        .dup_filter = c->dup_filter,
    };

    addon_bq_reset(&sc->q);
    sc->f = c->filter;
    sc->max_rate = c->max_rate;
    sc->slot = i;
    snprintf(s_name, sizeof(s_name), "addon:%s", s->man.id);

    int64_t t0 = esp_timer_get_time();
    esp_err_t err = ble_manager_scan_start(s_name, &p, on_adv, sc);

    addon_vm_io(esp_timer_get_time() - t0);

    if (err != ESP_OK)
    {
        heap_caps_free(sc);
        return ble_manager_scan_error();
    }

    addon_mem_account(&s->mem, 0, sizeof(scan_t));
    memset(&s_rate, 0, sizeof(s_rate));
    s_reports[i] = 0;
    s_dropped[i] = 0;
    s_sc = sc;
    s_owner = (uint8_t)(i + 1);
    return NULL;
}

bool addon_ble_stop(addon_slot_t *s)
{
    if (s_sc == NULL || s_owner != addon_slot_index(s) + 1)
    {
        return false;
    }

    drop_scan();
    return true;
}

void addon_ble_stopped(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);

    s_has_state[i] = false;
    __atomic_fetch_and(&s_dirty, ~(1u << i), __ATOMIC_ACQ_REL);

    if (s_sc != NULL && s_owner == i + 1)
    {
        drop_scan();                    /* nothing called: its VM goes */
        ESP_LOGI(TAG, "%s: its Bluetooth scan is ended", s->man.id);
    }
}

void addon_ble_info(uint8_t slot, bool *scanning, uint32_t *reports,
                    uint32_t *dropped, uint32_t *errors)
{
    *scanning = __atomic_load_n(&s_sc, __ATOMIC_ACQUIRE) != NULL &&
                __atomic_load_n(&s_owner, __ATOMIC_ACQUIRE) == slot + 1;
    *reports = __atomic_load_n(&s_reports[slot], __ATOMIC_RELAXED);
    *dropped = __atomic_load_n(&s_dropped[slot], __ATOMIC_RELAXED);
    *errors = __atomic_load_n(&s_errors[slot], __ATOMIC_RELAXED);
}

/* ---- what the add-on is shown ----------------------------------------------------- */

void addon_ble_handler(bvm *vm, addon_slot_t *s, const char *key, int arg)
{
    be_getglobal(vm, ADDON_BLE_MAP);
    be_pushstring(vm, key);

    if (arg != 0)
    {
        be_pushvalue(vm, arg);
    }
    else
    {
        be_pushnil(vm);
    }

    be_setindex(vm, -3);                /* replaces: be_data_insert never does */
    be_pop(vm, 3);

    if (key[0] == 's')
    {
        s_has_state[addon_slot_index(s)] = (arg != 0);
    }
}

/* the key and its value at the top of the map instance's data */
static void kv_done(bvm *vm)
{
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

static void kv_int(bvm *vm, const char *key, int64_t v)
{
    be_pushstring(vm, key);
    be_pushint(vm, (bint)v);
    kv_done(vm);
}

static void kv_bool(bvm *vm, const char *key, bool v)
{
    be_pushstring(vm, key);
    be_pushbool(vm, v);
    kv_done(vm);
}

static void kv_text(bvm *vm, const char *key, const char *t, size_t n)
{
    be_pushstring(vm, key);

    if (t != NULL)
    {
        be_pushnstring(vm, t, n);
    }
    else
    {
        be_pushnil(vm);
    }

    kv_done(vm);
}

static void kv_bytes(bvm *vm, const char *key, const uint8_t *b, size_t n)
{
    be_pushstring(vm, key);

    if (b != NULL)
    {
        be_pushbytes(vm, b, n);
    }
    else
    {
        be_pushnil(vm);
    }

    kv_done(vm);
}

void addon_ble_push_state(bvm *vm)
{
    const char *profile = ble_manager_ram_profile();

    be_newobject(vm, "map");            /* the instance, then its .p */
    kv_bool(vm, "enabled", ble_manager_is_ready());   /* up and in sync */
    kv_bool(vm, "connected", ble_manager_is_connected());
    kv_bool(vm, "secured", ble_manager_is_secured());
    kv_bool(vm, "pairing", ble_manager_pairing_is_enabled());
    kv_bool(vm, "scanning", ble_manager_scanning(NULL, 0));
    kv_text(vm, "profile", profile, strlen(profile));
    be_pop(vm, 1);                      /* the instance is left */
}

static void push_adv(bvm *vm, const addon_ble_rep_t *r)
{
    addon_ad_t ad;
    char text[ADDON_UUID_TEXT_MAX];

    addon_ad_parse(r->data, r->len, &ad);
    snprintf(text, sizeof(text), "%02x:%02x:%02x:%02x:%02x:%02x", r->addr[0],
             r->addr[1], r->addr[2], r->addr[3], r->addr[4], r->addr[5]);
    be_newobject(vm, "map");
    kv_text(vm, "addr", text, strlen(text));
    kv_int(vm, "addr_type", r->addr_type);
    kv_int(vm, "rssi", r->rssi);
    kv_text(vm, "name", ad.has_name ? (const char *)r->data + ad.name_off : NULL,
            ad.name_len);
    kv_bytes(vm, "mfg", ad.has_mfg ? r->data + ad.mfg_off : NULL, ad.mfg_len);
    kv_bytes(vm, "data", r->data, r->len);

    be_pushstring(vm, "uuids");
    be_newobject(vm, "list");

    for (uint8_t i = 0; i < ad.n_uuids; i++)
    {
        addon_uuid_format(&ad.uuid[i], text, sizeof(text));
        be_pushstring(vm, text);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    kv_done(vm);

    be_pushstring(vm, "svc");
    be_newobject(vm, "map");

    for (uint8_t i = 0; i < ad.n_svc; i++)
    {
        addon_uuid_format(&ad.svc[i].uuid, text, sizeof(text));
        kv_bytes(vm, text, r->data + ad.svc[i].off, ad.svc[i].len);
    }

    be_pop(vm, 1);
    kv_done(vm);
    be_pop(vm, 1);                      /* the adv map is left */
}

/* ---- addon_run: deliveries --------------------------------------------------------- */

/* as addon_serial_soft(): an exception is counted and logged and the add-on
   goes on; its time and memory limits are thrown on */
static void ble_soft(bvm *vm, addon_slot_t *s, int r, const char *key)
{
    if (r == BE_MALLOC_FAIL)
    {
        s->oom = true;
    }

    if (s->over_time || s->oom)
    {
        be_exit(vm, 0);
    }

    if (r != BE_OK)
    {
        int top = be_top(vm);

        __atomic_fetch_add(&s_errors[addon_slot_index(s)], 1, __ATOMIC_RELAXED);
        addon_warn(s, "ble %s: %s: %s (it goes on)", key,
                   (top >= 2 && be_isstring(vm, -2)) ? be_tostring(vm, -2)
                                                    : "error",
                   (top >= 1 && be_isstring(vm, -1)) ? be_tostring(vm, -1)
                                                    : "?");
    }
}

static void body(bvm *vm, void *arg)
{
    const call_t *d = arg;
    const char *key = (d->rep != NULL) ? "adv" : "state";

    be_getglobal(vm, ADDON_BLE_MAP);
    be_pushstring(vm, key);
    be_getindex(vm, -2);

    if (!be_isfunction(vm, -1))
    {
        be_pop(vm, be_top(vm));
        return;
    }

    if (d->rep != NULL)
    {
        push_adv(vm, d->rep);
    }
    else
    {
        addon_ble_push_state(vm);
    }

    ble_soft(vm, addon_vm_current(), be_pcall(vm, 1), key);
    be_pop(vm, be_top(vm));
}

static void deliver(addon_slot_t *s, const addon_ble_rep_t *rep)
{
    call_t c = { rep };
    addon_reason_t r = addon_vm_call(s, body, &c);

    if (r != ADDON_REASON_NONE)
    {
        addon_crash(s, r);
    }
}

static bool table_pending(void)
{
    portENTER_CRITICAL(&s_mux);

    bool p = s_sc != NULL && addon_bq_pending(&s_sc->q);

    portEXIT_CRITICAL(&s_mux);
    return p;
}

static void run_reports(bool (*stop_waits)(void))
{
    for (int k = 0; k < DELIVERIES && s_sc != NULL && !stop_waits(); k++)
    {
        int64_t now = addon_now_ms();
        unsigned rate = s_sc->max_rate;
        addon_ble_rep_t rep;

        if (addon_brate_wait_ms(&s_rate, now, rate) != 0)
        {
            break;
        }

        portENTER_CRITICAL(&s_mux);

        bool have = addon_bq_take(&s_sc->q, &rep);

        portEXIT_CRITICAL(&s_mux);

        if (!have)
        {
            break;
        }

        (void)addon_brate_take(&s_rate, now, rate);
        __atomic_fetch_add(&s_reports[s_owner - 1], 1, __ATOMIC_RELAXED);
        deliver(addon_slot(s_owner - 1), &rep);
    }
}

static void run_states(bool (*stop_waits)(void))
{
    for (size_t i = 0; i < addon_slot_count() && !stop_waits(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);
        int64_t now = addon_now_ms();

        if ((__atomic_load_n(&s_dirty, __ATOMIC_ACQUIRE) & (1u << i)) == 0)
        {
            continue;
        }

        if (!s_has_state[i] || s->vm == NULL || s->state != ADDON_STATE_RUNNING)
        {
            __atomic_fetch_and(&s_dirty, ~(1u << i), __ATOMIC_ACQ_REL);
            continue;
        }

        if (addon_ble_state_wait_ms(s_state_ms[i], now) == 0)
        {
            __atomic_fetch_and(&s_dirty, ~(1u << i), __ATOMIC_ACQ_REL);
            s_state_ms[i] = now;
            deliver(s, NULL);
        }
    }
}

void addon_ble_run(bool (*stop_waits)(void))
{
    __atomic_store_n(&s_posted, false, __ATOMIC_RELEASE);

    if (__atomic_exchange_n(&s_recon, false, __ATOMIC_ACQ_REL))
    {
        reconcile();
    }

    run_reports(stop_waits);
    run_states(stop_waits);
}

/* ---- addon_run's wait ------------------------------------------------------------------ */

bool addon_ble_due(int64_t *due_ms)
{
    int64_t now = addon_now_ms();
    bool any = false;

    if (s_sc != NULL && table_pending())
    {
        *due_ms = now + addon_brate_wait_ms(&s_rate, now, s_sc->max_rate);
        any = true;
    }

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        uint32_t w = addon_ble_state_wait_ms(s_state_ms[i], now);
        int64_t t = now + w;

        if ((__atomic_load_n(&s_dirty, __ATOMIC_ACQUIRE) & (1u << i)) != 0 &&
            s_has_state[i] && (!any || t < *due_ms))
        {
            *due_ms = t;
            any = true;
        }
    }

    return any;
}

bool addon_ble_waiting(void)
{
    int64_t due;

    /* work that is due now: a look at the scan, a report the rate lets
       through, an on_state past its 100 ms. Work for later is addon_ble_due() */
    return __atomic_load_n(&s_recon, __ATOMIC_ACQUIRE) ||
           (addon_ble_due(&due) && due <= addon_now_ms());
}
