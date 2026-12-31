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
 * @file addon_ble_pick.c
 * @brief The Bluetooth device picker's state and its two sides (2026-12-31):
 *        the HTTP task records a request and waits for addon_run, which starts
 *        and ends the search (it owns the shared scan, addon_ble.c), and the
 *        NimBLE host task offers each report (addon_pick_offer). The rules are
 *        addon_ble_pick_core.c, the route addon_ble_pick_http.c.
 *
 * All of the state is under ble_mux (a spin lock: the host task is one of its
 * users, so each critical section is a short copy or one bounded table put).
 * The scan is the add-ons' shared scan with the picker as one more request,
 * not a subscription: it has no queue and no rate, and the results go only to
 * the settings page.
 */
#include "addon_ble_pick.h"
#include "addon_ble_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "ble_manager.h"

typedef struct
{
    uint8_t           slot;
    char              key[ADDON_KEY_LEN];
    addon_pick_decl_t f;
} pick_req_t;

typedef struct
{
    bool               active;          /* the scan runs for the picker        */
    bool               held;            /* an ended search's results wait      */
    uint8_t            slot;
    char               key[ADDON_KEY_LEN];
    addon_pick_decl_t  f;
    int64_t            deadline_ms;
    int64_t            poll_ms;         /* the last GET                        */
    char               err[160];
    addon_pick_table_t tab;
    bool               req_start;       /* a POST waits for addon_run          */
    pick_req_t         req;
    uint32_t           req_seq;
    uint32_t           done_seq;
    char               start_err[160];  /* of the request done_seq answers     */
    uint32_t           abandon_seq;     /* a POST that gave up waiting for it  */
    bool               lost;            /* a search of lost_slot was replaced  */
    uint8_t            lost_slot;
    char               lost_key[ADDON_KEY_LEN];
} pick_t;

/* PSRAM like the slots: every access is under ble_mux, the host task's too
   (on_adv is not IRAM code) */
static pick_t s_pk EXT_RAM_BSS_ATTR;

bool addon_pick_active(void)
{
    return __atomic_load_n(&s_pk.active, __ATOMIC_ACQUIRE);
}

/* ---- the host task ------------------------------------------------------------------ */

void addon_pick_offer(const uint8_t addr[6], uint8_t addr_type, int8_t rssi,
                      const uint8_t *raw, const addon_ad_t *ad)
{
    if (!addon_pick_active())
    {
        return;
    }

    portENTER_CRITICAL(&ble_mux);

    if (s_pk.active && addon_pick_match(&s_pk.f, ad, raw))
    {
        (void)addon_pick_table_put(&s_pk.tab, addr, addr_type, rssi,
                                   ad->has_name ? (const char *)raw + ad->name_off : NULL,
                                   ad->has_name ? ad->name_len : 0);
    }

    portEXIT_CRITICAL(&ble_mux);
}

/* ---- addon_run ------------------------------------------------------------------------ */

static void ended(bool keep, const char *why)
{
    portENTER_CRITICAL(&ble_mux);

    if (why != NULL)
    {
        snprintf(s_pk.err, sizeof(s_pk.err), "%s", why);
    }

    s_pk.active = false;
    s_pk.held = keep;
    portEXIT_CRITICAL(&ble_mux);
}

void addon_pick_scan_ended(const char *why)
{
    if (addon_pick_active())
    {
        ended(true, why);
    }
}

static void do_start(const pick_req_t *r, uint32_t seq)
{
    int64_t now = addon_now_ms();
    const char *err = NULL;

    addon_ble_reconcile();                      /* a scan ended behind our back is not ours */

    bool joined = addon_ble_pick_joined();     /* the scan is ours already */

    portENTER_CRITICAL(&ble_mux);

    if (s_pk.active && s_pk.slot != r->slot)
    {
        s_pk.lost = true;                       /* its page is told it lost */
        s_pk.lost_slot = s_pk.slot;
        memcpy(s_pk.lost_key, s_pk.key, sizeof(s_pk.lost_key));
    }

    if (s_pk.lost && s_pk.lost_slot == r->slot)
    {
        s_pk.lost = false;                      /* it searches again */
    }

    s_pk.slot = r->slot;
    memcpy(s_pk.key, r->key, sizeof(s_pk.key));
    s_pk.f = r->f;
    addon_pick_table_reset(&s_pk.tab);
    s_pk.deadline_ms = now + (int64_t)ADDON_PICK_RUN_S * 1000;
    s_pk.poll_ms = now;
    s_pk.err[0] = '\0';
    s_pk.held = false;
    s_pk.active = true;                         /* before the scan: its reports find us */
    portEXIT_CRITICAL(&ble_mux);

    if (!joined)
    {
        err = addon_ble_pick_join();
    }

    portENTER_CRITICAL(&ble_mux);

    /* its POST may have given up while the scan started: then nobody will
       poll, and no search may run (addon_run leaves the scan below) */
    if (err != NULL || addon_pick_req_fate(seq, s_pk.req_seq, s_pk.abandon_seq) ==
                       ADDON_PICK_REQ_ABANDONED)
    {
        s_pk.active = false;
        s_pk.held = false;
        addon_pick_table_reset(&s_pk.tab);
    }

    snprintf(s_pk.start_err, sizeof(s_pk.start_err), "%s", (err != NULL) ? err : "");
    s_pk.done_seq = seq;
    portEXIT_CRITICAL(&ble_mux);
}

void addon_pick_service(void)
{
    pick_req_t r = { 0 };
    uint32_t seq = 0;
    bool start = false;

    portENTER_CRITICAL(&ble_mux);

    if (s_pk.req_start)
    {
        s_pk.req_start = false;

        if (addon_pick_req_takeable(true, s_pk.req_seq, s_pk.abandon_seq))
        {
            r = s_pk.req;
            seq = s_pk.req_seq;
            start = true;
        }
    }

    portEXIT_CRITICAL(&ble_mux);

    if (start)
    {
        do_start(&r, seq);
    }

    if (addon_pick_active())
    {
        addon_ble_reconcile();                  /* Bluetooth may have ended the scan */
    }

    if (addon_pick_active())
    {
        portENTER_CRITICAL(&ble_mux);

        int64_t deadline = s_pk.deadline_ms;
        int64_t poll = s_pk.poll_ms;

        portEXIT_CRITICAL(&ble_mux);

        if (addon_pick_ended(addon_now_ms(), deadline, poll) != ADDON_PICK_GOING)
        {
            ended(true, NULL);                  /* the results stay for the page */
        }
    }

    /* ended, deleted or timed out: the controller follows the add-ons again */
    if (!addon_pick_active() && addon_ble_pick_joined())
    {
        addon_ble_pick_leave();
    }
}

void addon_pick_halt(void)
{
    portENTER_CRITICAL(&ble_mux);
    s_pk.active = false;
    s_pk.held = false;
    s_pk.req_start = false;
    s_pk.lost = false;
    s_pk.err[0] = '\0';
    addon_pick_table_reset(&s_pk.tab);
    portEXIT_CRITICAL(&ble_mux);
    addon_ble_pick_leave();
}

bool addon_pick_waiting(void)
{
    bool req;
    bool act;
    int64_t deadline;
    int64_t poll;

    portENTER_CRITICAL(&ble_mux);
    req = s_pk.req_start;
    act = s_pk.active;
    deadline = s_pk.deadline_ms;
    poll = s_pk.poll_ms;
    portEXIT_CRITICAL(&ble_mux);

    if (req || (!act && addon_ble_pick_joined()))
    {
        return true;
    }

    return act && addon_pick_ended(addon_now_ms(), deadline, poll) != ADDON_PICK_GOING;
}

bool addon_pick_due(int64_t *due_ms)
{
    int64_t t;

    portENTER_CRITICAL(&ble_mux);

    bool act = s_pk.active;
    int64_t deadline = s_pk.deadline_ms;
    int64_t idle = s_pk.poll_ms + (int64_t)ADDON_PICK_WATCH_S * 1000 + 1;

    portEXIT_CRITICAL(&ble_mux);

    if (!act)
    {
        return false;
    }

    t = (deadline < idle) ? deadline : idle;
    *due_ms = t;
    return true;
}

/* ---- the HTTP task ------------------------------------------------------------------------- */

const char *addon_pick_ready(void)
{
    return ble_manager_is_ready() ? NULL : ADDON_PICK_ERR_OFF;
}

/* the answer of request @p mine; with @p give_up a request not answered yet is
   marked abandoned, under the same lock that do_start answers under */
static bool answered(uint32_t mine, bool give_up, char *err, size_t n)
{
    bool done;

    portENTER_CRITICAL(&ble_mux);
    done = (int32_t)(s_pk.done_seq - mine) >= 0;

    if (done)
    {
        snprintf(err, n, "%s", s_pk.start_err);
    }
    else if (give_up)
    {
        s_pk.abandon_seq = mine;
    }

    portEXIT_CRITICAL(&ble_mux);
    return done;
}

bool addon_pick_start(uint8_t slot, const char *key, const addon_pick_decl_t *f,
                      char *err, size_t n)
{
    uint32_t mine;

    portENTER_CRITICAL(&ble_mux);
    s_pk.req.slot = slot;
    snprintf(s_pk.req.key, sizeof(s_pk.req.key), "%s", key);
    s_pk.req.f = *f;
    s_pk.req_start = true;
    mine = ++s_pk.req_seq;
    portEXIT_CRITICAL(&ble_mux);
    addon_wake();

    for (int waited = 0; waited < ADDON_PICK_WAIT_MS; waited += 20)
    {
        if (answered(mine, false, err, n))
        {
            return err[0] == '\0';
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }

    /* gives up: a search that starts after this is ended by addon_run */
    if (answered(mine, true, err, n))
    {
        return err[0] == '\0';
    }

    snprintf(err, n, "%s", ADDON_PICK_ERR_LATE);
    return false;
}

void addon_pick_stop(uint8_t slot)
{
    bool mine;

    portENTER_CRITICAL(&ble_mux);
    mine = (s_pk.active || s_pk.held) && s_pk.slot == slot;

    if (s_pk.lost && s_pk.lost_slot == slot)
    {
        s_pk.lost = false;                      /* its page leaves */
    }

    if (mine)
    {
        s_pk.active = false;                    /* the host task stops offering now */
        s_pk.held = false;
        s_pk.err[0] = '\0';
        addon_pick_table_reset(&s_pk.tab);
    }

    portEXIT_CRITICAL(&ble_mux);

    if (mine)
    {
        addon_wake();                           /* addon_run lets the controller follow */
    }
}

void addon_pick_snapshot(uint8_t slot, addon_pick_snap_t *s)
{
    int64_t now = addon_now_ms();

    memset(s, 0, sizeof(*s));
    portENTER_CRITICAL(&ble_mux);

    if ((s_pk.active || s_pk.held) && s_pk.slot == slot)
    {
        s->v.scanning = s_pk.active;
        s->v.left_s = s_pk.active ? addon_pick_left_s(now, s_pk.deadline_ms) : 0;
        memcpy(s->key, s_pk.key, sizeof(s->key));
        memcpy(s->err, s_pk.err, sizeof(s->err));
        s->tab = s_pk.tab;
        s->v.key = s->key;
        s->v.error = s->err;
        s->v.table = &s->tab;

        if (s_pk.active)
        {
            s_pk.poll_ms = now;                 /* the page is still watching */
        }
    }
    else if (s_pk.lost && s_pk.lost_slot == slot)
    {
        /* another add-on's page took the search: this page is told, with the
           key it searched for */
        memcpy(s->key, s_pk.lost_key, sizeof(s->key));
        snprintf(s->err, sizeof(s->err), "%s", ADDON_PICK_ERR_REPLACED);
        s->v.key = s->key;
        s->v.error = s->err;
    }

    portEXIT_CRITICAL(&ble_mux);
}

/* ---- ble.connect:picked ---------------------------------------------------------------------- */

bool addon_pick_slot_allows(const addon_slot_t *s, const uint8_t addr[6])
{
    const addon_hooks_t *h = &s->man.hooks;
    char vals[ADDON_PICK_PER_ADDON][ADDON_SET_DEV_LEN + 1];
    const char *ptr[ADDON_PICK_PER_ADDON];
    size_t n = 0;

    addon_lock();

    for (uint8_t i = 0; i < h->n_pick && n < ADDON_PICK_PER_ADDON; i++)
    {
        const char *v = s->set[h->pick[i].setting].s;

        snprintf(vals[n], sizeof(vals[n]), "%s", (v != NULL) ? v : "");
        ptr[n] = vals[n];
        n++;
    }

    addon_unlock();
    return addon_pick_allowed(addr, ptr, n);
}
