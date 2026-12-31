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
 * @file addon_ble_conn_run.c
 * @brief addon_run's side of an add-on's Bluetooth connection (2026-12-30):
 *        the events of the link, taken in order from its queue and given to
 *        the add-on's callbacks, the keeping of the link's state, the end of a
 *        lease, and the time of the next work. Split from addon_ble_conn.c
 *        (the link and its requests).
 */
#include "addon_ble_conn_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "ble_manager.h"

static const char *TAG = "addon_manager";

/* ---- addon_run: the events -------------------------------------------------------------- */

/* a call into the add-on's callback; false when the add-on crashed (its state is gone) */
static bool call(addon_slot_t *s, const addon_conn_call_t *c)
{
    addon_reason_t r = addon_ble_conn_deliver(s, c);

    if (r != ADDON_REASON_NONE)
    {
        addon_crash(s, r);
        return false;
    }

    return true;
}

static void op_fail_all(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);
    addon_cop_t op;
    char key[ADDON_CONN_KEY_MAX];

    while (cn_conn[i] != NULL && addon_cops_take_any(&cn_conn[i]->ops, &op))
    {
        addon_conn_call_t c = { .key = key, .text = "disconnected" };

        addon_conn_op_key(key, sizeof(key), op.op);

        if (op.kind == ADDON_COP_READ || op.kind == ADDON_COP_WRITE)
        {
            c.kind = (op.kind == ADDON_COP_READ) ? ADDON_CC_READ : ADDON_CC_WRITE;

            if (op.has_fn && !call(s, &c))
            {
                return;
            }
        }
        else if (op.kind == ADDON_COP_DISC)
        {
            c.kind = ADDON_CC_DISCOVERED;       /* 2026-12-31: fn(nil, "disconnected") */

            if (!call(s, &c))
            {
                return;
            }
        }
    }
}

static void on_up(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    bool ours_ending = cn_end[i] != ADDON_CONN_END_NONE;

    cn_phase[i] = ours_ending ? PH_ENDING : PH_UP;
    cn_up_ms[i] = addon_now_ms();
    cn_mtu[i] = ev->mtu;
    __atomic_fetch_add(&cn_connects[i], 1, __ATOMIC_RELAXED);

    if (!ours_ending)
    {
        addon_conn_call_t c = { .kind = ADDON_CC_CONNECT_OK, .key = "connect", .mtu = ev->mtu,
                                .ok = true };

        (void)call(s, &c);
    }
}

static void on_failed(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    char text[48];
    const char *word = ble_manager_central_error_text(ev->status);

    addon_conn_fail_text(word, ev->reason, text, sizeof(text));
    cn_phase[i] = PH_IDLE;
    cn_link[i] = 0;

    if (strcmp(word, "cancelled") != 0)
    {
        __atomic_fetch_add(&cn_fails[i], 1, __ATOMIC_RELAXED);
    }

    addon_conn_call_t c = { .kind = ADDON_CC_CONNECT_FAIL, .key = "connect", .text = text };

    (void)call(s, &c);
}

static void on_down(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    const char *reason = addon_conn_down_reason((addon_conn_end_t)cn_end[i],
                                                ble_manager_central_error_text(ev->status),
                                                ev->reason);

    cn_phase[i] = PH_IDLE;
    cn_link[i] = 0;
    cn_end[i] = ADDON_CONN_END_NONE;
    op_fail_all(s);

    if (cn_conn[i] != NULL)
    {
        addon_csubs_clear(&cn_conn[i]->subs);
        addon_cops_clear(&cn_conn[i]->ops);
    }

    if (s->state == ADDON_STATE_RUNNING && cn_conn[i] != NULL)
    {
        addon_conn_call_t c = { .kind = ADDON_CC_DISC, .key = "disc", .text = reason };

        (void)call(s, &c);
    }
}

static void on_value(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    addon_cop_t op;
    char key[ADDON_CONN_KEY_MAX];
    const char *err = ble_manager_central_error_text(ev->status);
    bool ok = ev->status == 0;

    if (!addon_cops_take(&cn_conn[i]->ops, ev->op, &op))
    {
        return;
    }

    if (ev->kind == ADDON_CEV_SUBSCRIBED)
    {
        if (!ok && op.kind == ADDON_COP_SUB)
        {
            addon_conn_call_t f = { .kind = ADDON_CC_FORGET, .key = key };

            (void)addon_csubs_remove(&cn_conn[i]->subs, op.svc, op.chr);
            addon_conn_sub_key(key, sizeof(key), op.svc, op.chr);
            addon_ble_note(s, ADDON_NOTE_OPFAIL, "ble.subscribe failed: %s", err);
            (void)call(s, &f);
        }

        return;
    }

    if (ev->cut)
    {
        addon_ble_note(s, ADDON_NOTE_CUT, "ble: a value of %u bytes was cut to %u",
                       (unsigned)ev->full_len, (unsigned)ADDON_CONN_DATA);
    }

    if (!op.has_fn)
    {
        if (!ok)
        {
            addon_ble_note(s, ADDON_NOTE_OPFAIL, "ble.%s failed: %s",
                           op.kind == ADDON_COP_READ ? "read" : "write", err);
        }

        return;
    }

    addon_conn_call_t c = { .kind = (ev->kind == ADDON_CEV_READ) ? ADDON_CC_READ : ADDON_CC_WRITE,
                            .key = key, .text = err, .data = ev->data, .len = ev->len,
                            .ok = ok };

    addon_conn_op_key(key, sizeof(key), ev->op);
    (void)call(s, &c);
}

/* 2026-12-31: the answer of ble.services: fn(list, nil, more) or fn(nil, err). The entries
   are in the connection's buffer, which no new discovery touches before the op is out
   of the table (taken here), and the list is built before the callback runs. */
static void on_discovered(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    addon_cop_t op;
    char key[ADDON_CONN_KEY_MAX];
    conn_t *cn = cn_conn[i];

    /* the kind first (2026-12-31): a mismatch leaves the op to its own answer */
    if (!addon_cops_peek_kind(&cn->ops, ev->op, ADDON_COP_DISC) ||
        !addon_cops_take(&cn->ops, ev->op, &op))
    {
        return;
    }

    addon_conn_call_t c = { .kind = ADDON_CC_DISCOVERED, .key = key,
                            .text = ble_manager_central_error_text(ev->status),
                            .ok = ev->status == 0, .len = ev->len, .more = ev->cut,
                            .disc = (cn->disc != NULL) ? cn->disc->e : NULL };

    addon_conn_op_key(key, sizeof(key), ev->op);
    (void)call(s, &c);
}

static void on_notify(addon_slot_t *s, const addon_cev_t *ev)
{
    uint8_t i = addon_slot_index(s);
    char key[ADDON_CONN_KEY_MAX];
    addon_conn_call_t c = { .kind = ADDON_CC_NOTIFY, .key = key, .data = ev->data,
                            .len = ev->len, .ok = true, .gap = ev->gap };

    if (!addon_csubs_has(&cn_conn[i]->subs, ev->svc, ev->chr))
    {
        return;
    }

    if (ev->cut)
    {
        addon_ble_note(s, ADDON_NOTE_CUT, "ble: a value of %u bytes was cut to %u",
                       (unsigned)ev->full_len, (unsigned)ADDON_CONN_DATA);
    }

    addon_conn_sub_key(key, sizeof(key), ev->svc, ev->chr);
    (void)call(s, &c);
}

static void handle(addon_slot_t *s, const addon_cev_t *ev)
{
    switch (ev->kind)
    {
        case ADDON_CEV_UP:     on_up(s, ev); break;
        case ADDON_CEV_FAILED: on_failed(s, ev); break;
        case ADDON_CEV_DOWN:   on_down(s, ev); break;
        case ADDON_CEV_NOTIFY: on_notify(s, ev); break;
        case ADDON_CEV_DISCOVERED: on_discovered(s, ev); break;
        default:               on_value(s, ev); break;
    }
}

/* the queue overflowed on the host task: the link ends */
static void end_on_overflow(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);

    if (cn_conn[i] != NULL &&
        __atomic_exchange_n(&cn_conn[i]->overflow, false, __ATOMIC_ACQ_REL))
    {
        addon_warn(s, "ble: event queue full, connection ended");
        (void)addon_ble_conn_disconnect(s);
    }
}

static void run_lease(addon_slot_t *s, int64_t now)
{
    uint8_t i = addon_slot_index(s);
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];

    if (cn_phase[i] != PH_UP || addon_manifest_ble_conn(&s->man) != ADDON_BLE_CONN_LEASE ||
        now < addon_conn_lease_end_ms(cn_up_ms[i], addon_manifest_ble_lease_s(&s->man)))
    {
        return;
    }

    /* an event waits (a DOWN the device caused may be among them): it is
       delivered first, and the lease is looked at again after it (2026-12-30) */
    bool pending;

    portENTER_CRITICAL(&ble_mux);
    pending = cn_conn[i] != NULL && addon_cq_pending(&cn_conn[i]->q);
    portEXIT_CRITICAL(&ble_mux);

    /* (a flood of notifications does not hold the lease past a second) */
    if (pending && now < addon_conn_lease_end_ms(cn_up_ms[i], addon_manifest_ble_lease_s(&s->man)) +
                         ADDON_CONN_LEASE_GRACE_MS)
    {
        return;
    }

    cn_owner_of(s, owner, sizeof(owner));
    cn_end[i] = ADDON_CONN_END_LEASE;
    cn_phase[i] = PH_ENDING;

    if (ble_manager_central_disconnect(owner, cn_link[i], w) != ESP_OK)
    {
        ESP_LOGD(TAG, "%s: lease end: %s", s->man.id, w);   /* its DOWN is waiting */
    }
}

#define EVENTS_PER_PASS 8

void addon_ble_conn_run(bool (*stop_waits)(void))
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        for (int k = 0; k < EVENTS_PER_PASS && cn_conn[i] != NULL && !stop_waits(); k++)
        {
            addon_cev_t ev;
            bool have;
            conn_t *c = cn_conn[i];

            portENTER_CRITICAL(&ble_mux);
            have = addon_cq_take(&c->q, &ev);
            __atomic_store_n(&cn_ndrop[i], c->q.dropped, __ATOMIC_RELAXED);
            portEXIT_CRITICAL(&ble_mux);

            if (!have)
            {
                break;
            }

            if (s->vm != NULL && s->state == ADDON_STATE_RUNNING)
            {
                handle(s, &ev);
            }
        }

        if (cn_conn[i] != NULL && s->vm != NULL && s->state == ADDON_STATE_RUNNING)
        {
            end_on_overflow(s);
            run_lease(s, addon_now_ms());
        }
    }
}

bool addon_ble_conn_due(int64_t *due_ms)
{
    bool any = false;
    int64_t now = addon_now_ms();

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        const addon_slot_t *s = addon_slot((uint8_t)i);
        conn_t *c = cn_conn[i];
        int64_t t = 0;
        bool have = false;
        bool pending;

        if (c == NULL)
        {
            continue;
        }

        portENTER_CRITICAL(&ble_mux);
        pending = addon_cq_pending(&c->q);
        portEXIT_CRITICAL(&ble_mux);

        if (pending || __atomic_load_n(&c->overflow, __ATOMIC_ACQUIRE))
        {
            t = now;                    /* an event waits */
            have = true;
        }
        else if (cn_phase[i] == PH_UP &&
                 addon_manifest_ble_conn(&s->man) == ADDON_BLE_CONN_LEASE)
        {
            t = addon_conn_lease_end_ms(cn_up_ms[i], addon_manifest_ble_lease_s(&s->man));
            have = true;
        }

        if (have && (!any || t < *due_ms))
        {
            *due_ms = t;
            any = true;
        }
    }

    return any;
}

bool addon_ble_conn_waiting(void)
{
    int64_t due;

    return addon_ble_conn_due(&due) && due <= addon_now_ms();
}
