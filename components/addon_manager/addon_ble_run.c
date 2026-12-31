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
 * @file addon_ble_run.c
 * @brief addon_run's side of the Bluetooth scan (2026-12-28): the
 *        handlers, the deliveries (each subscription at its own rate) and
 *        the on_state calls, with the time of the next work. Split from
 *        addon_ble.c, which holds the subscriptions.
 */
#include <stdio.h>
#include <string.h>

#include "berry.h"

#include "addon_ble.h"
#include "addon_ble_conn.h"
#include "addon_ble_pick.h"
#include "addon_ble_private.h"

#define DELIVERIES      8           /* reports a pass of addon_run, each    */

typedef struct
{
    const addon_ble_rep_t *rep;     /* NULL: an on_state call              */
} call_t;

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
        ble_has_state[addon_slot_index(s)] = (arg != 0);
    }
}

/* ---- addon_run: deliveries --------------------------------------------------------- */

/* as addon_serial_soft(): an exception is counted and logged and the add-on
   goes on; its time and memory limits are thrown on */
void addon_ble_soft(bvm *vm, addon_slot_t *s, int r, const char *key)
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

        __atomic_fetch_add(&ble_errors[addon_slot_index(s)], 1, __ATOMIC_RELAXED);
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
        addon_ble_push_adv(vm, d->rep);
    }
    else
    {
        addon_ble_push_state(vm);
    }

    addon_ble_soft(vm, addon_vm_current(), be_pcall(vm, 1), key);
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

static bool table_pending(const scan_t *sc)
{
    portENTER_CRITICAL(&ble_mux);

    bool p = addon_bq_pending(&sc->q);

    portEXIT_CRITICAL(&ble_mux);
    return p;
}

/* a handler may end its own subscription (or crash): ble_sub[i] is read again
   for every report */
static void run_reports(bool (*stop_waits)(void))
{
    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        for (int k = 0; k < DELIVERIES && ble_sub[i] != NULL && !stop_waits(); k++)
        {
            scan_t *sc = ble_sub[i];
            int64_t now = addon_now_ms();
            unsigned rate = sc->max_rate;
            addon_ble_rep_t rep;

            if (addon_brate_wait_ms(&sc->rate, now, rate) != 0)
            {
                break;
            }

            portENTER_CRITICAL(&ble_mux);

            bool have = addon_bq_take(&sc->q, &rep);

            portEXIT_CRITICAL(&ble_mux);

            if (!have)
            {
                break;
            }

            (void)addon_brate_take(&sc->rate, now, rate);
            __atomic_fetch_add(&ble_reports[i], 1, __ATOMIC_RELAXED);
            addon_ble_conn_note_report((uint8_t)i, rep.addr, rep.addr_type);  /* 2026-12-30 */
            deliver(addon_slot((uint8_t)i), &rep);
        }
    }
}

static void run_states(bool (*stop_waits)(void))
{
    for (size_t i = 0; i < addon_slot_count() && !stop_waits(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);
        int64_t now = addon_now_ms();

        if ((__atomic_load_n(&ble_dirty, __ATOMIC_ACQUIRE) & (1u << i)) == 0)
        {
            continue;
        }

        if (!ble_has_state[i] || s->vm == NULL || s->state != ADDON_STATE_RUNNING)
        {
            __atomic_fetch_and(&ble_dirty, ~(1u << i), __ATOMIC_ACQ_REL);
            continue;
        }

        if (addon_ble_state_wait_ms(ble_state_ms[i], now) == 0)
        {
            __atomic_fetch_and(&ble_dirty, ~(1u << i), __ATOMIC_ACQ_REL);
            ble_state_ms[i] = now;
            deliver(s, NULL);
        }
    }
}

void addon_ble_run(bool (*stop_waits)(void))
{
    __atomic_store_n(&ble_posted, false, __ATOMIC_RELEASE);

    if (__atomic_exchange_n(&ble_recon, false, __ATOMIC_ACQ_REL))
    {
        addon_ble_reconcile();
    }

    addon_pick_service();               /* 2026-12-31: the device picker */
    run_reports(stop_waits);
    run_states(stop_waits);
    addon_ble_conn_run(stop_waits);     /* 2026-12-30: the links' events and leases */
}

/* ---- addon_run's wait ------------------------------------------------------------------ */

bool addon_ble_due(int64_t *due_ms)
{
    int64_t now = addon_now_ms();
    bool any = false;

    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        scan_t *sc = ble_sub[i];

        if (sc != NULL && table_pending(sc))
        {
            int64_t t = now + addon_brate_wait_ms(&sc->rate, now, sc->max_rate);

            if (!any || t < *due_ms)
            {
                *due_ms = t;
                any = true;
            }
        }
    }

    int64_t ct;

    if (addon_ble_conn_due(&ct) && (!any || ct < *due_ms))
    {
        *due_ms = ct;
        any = true;
    }

    if (addon_pick_due(&ct) && (!any || ct < *due_ms))
    {
        *due_ms = ct;                   /* the picker's time is over (2026-12-31) */
        any = true;
    }

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        uint32_t w = addon_ble_state_wait_ms(ble_state_ms[i], now);
        int64_t t = now + w;

        if ((__atomic_load_n(&ble_dirty, __ATOMIC_ACQUIRE) & (1u << i)) != 0 &&
            ble_has_state[i] && (!any || t < *due_ms))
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
    return __atomic_load_n(&ble_recon, __ATOMIC_ACQUIRE) || addon_pick_waiting() ||
           (addon_ble_due(&due) && due <= addon_now_ms());
}
