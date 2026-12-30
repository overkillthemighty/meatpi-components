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
 * @file ble_manager_central.c
 * @brief The central (2026-12-30; README "The central"): up to
 *        BLE_MANAGER_CENTRAL_MAX Bluetooth LE links that owners ("addon:<id>")
 *        open to devices. This file keeps the link table, the events to the
 *        owners, the connect (one at a time, with the scan arbiter's scan
 *        paused) and the calls that queue requests or end a link. The rest:
 *        ble_manager_central_gap.c (the links' GAP events, the refusal of
 *        pairing), ble_manager_central_gatt.c (the requests: discovery, read,
 *        write, subscribe, notifications), ble_manager_central_life.c (the
 *        owner's barrier, the stack's lifetime), and the judgement, pure and
 *        host-tested, in ble_manager_central_core.c.
 *
 *        The links have a GAP callback of their own: the phone link's
 *        (ble_manager_gatt_nimble.c) is not touched, and a central link's
 *        events never reach it. A link never pairs and never bonds. The
 *        WiCAN's own GATT server needs an encrypted, authenticated link for
 *        every characteristic that matters, which these links never get.
 *
 *        Threads: the calls run on the caller's task and only change the
 *        table under one short critical section (no host call, no callback,
 *        no log inside it); everything that talks GATT runs on the host task
 *        (a request is queued, then an event on the host's queue runs the
 *        links), so the events always come from the host task, never
 *        inside the call that asked, and the owners' callbacks only copy and
 *        wake. The callback of an owner is never called after
 *        ble_manager_central_end_owner() returned.
 */
#include <stdio.h>
#include <string.h>

#include "sdkconfig.h"

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/portmacro.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "host/ble_hs.h"
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"

#include "ble_manager_central_private.h"
#include "ble_manager_ctrl.h"
#include "ble_manager_private.h"

_Static_assert(BLM_HS_ENOMEM == BLE_HS_ENOMEM, "BLE_HS_ENOMEM");
_Static_assert(BLM_HS_ENOTCONN == BLE_HS_ENOTCONN, "BLE_HS_ENOTCONN");
_Static_assert(BLM_HS_ETIMEOUT == BLE_HS_ETIMEOUT, "BLE_HS_ETIMEOUT");
_Static_assert(BLM_HS_EDONE == BLE_HS_EDONE, "BLE_HS_EDONE");
_Static_assert(BLM_HS_ATT_BASE == 0x100, "BLE_HS_ERR_ATT_BASE");
_Static_assert(BLM_HS_HCI_BASE == 0x200, "BLE_HS_ERR_HCI_BASE");

static const char *TAG = "ble_manager";

static blm_cen_link_t s_links[BLE_MANAGER_CENTRAL_MAX] EXT_RAM_BSS_ATTR;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
static bool s_stopping;             /* the stack goes down (under the lock)   */
static uint32_t s_op_ctr;           /* op ids (under the lock)                */
static struct ble_npl_event s_kick_ev;
static bool s_kick_ready;
/* the host-task call (blm_cen_on_host): one at a time */
static struct ble_npl_event s_rpc_ev;
static SemaphoreHandle_t s_rpc_mtx;
static StaticSemaphore_t s_rpc_mtx_buf;
static void (*s_rpc_fn)(void *);
static uint8_t s_rpc_arg[48];       /* a copy of the caller's argument */
static blm_rpc_t s_rpc;
static blm_cbt_t s_cbt;             /* owner callbacks in flight (the lock) */

void blm_cen_lock(void)
{
    portENTER_CRITICAL(&s_mux);
}

void blm_cen_unlock(void)
{
    portEXIT_CRITICAL(&s_mux);
}

blm_cen_link_t *blm_cen_link_at(uint8_t idx)
{
    return idx < BLE_MANAGER_CENTRAL_MAX ? &s_links[idx] : NULL;
}

uintptr_t blm_cen_token(const blm_cen_link_t *l)
{
    return (uintptr_t)l->idx | ((uintptr_t)l->gen << 8);
}

blm_cen_link_t *blm_cen_link_of(uintptr_t token)
{
    uint8_t idx = (uint8_t)(token & 0xFF);
    blm_cen_link_t *l = blm_cen_link_at(idx);
    bool ok;

    if (l == NULL)
    {
        return NULL;
    }

    blm_cen_lock();
    ok = l->state != BLM_CL_FREE && l->gen == (uint8_t)(token >> 8);
    blm_cen_unlock();
    return ok ? l : NULL;
}

const char *ble_manager_central_error_text(int status)
{
    return blm_cen_status_text(status);
}

/* the refusal's sentence goes to the caller's own buffer (2026-12-30: it was
   one shared string, so one owner could read another's) */
static esp_err_t refuse(char *why, blm_cen_verdict_t v)
{
    if (why != NULL)
    {
        strlcpy(why, blm_cen_sentence(v), BLE_MANAGER_CENTRAL_WHY);
    }

    return blm_cen_esp_err(v);
}

static esp_err_t refuse_rc(char *why, int rc)
{
    if (why != NULL)
    {
        blm_cen_other_sentence(rc, why, BLE_MANAGER_CENTRAL_WHY);
    }

    return ESP_FAIL;
}

uint32_t blm_cen_now_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

void blm_cen_addr_text(const blm_cen_link_t *l, char *out, size_t cap)
{
    snprintf(out, cap, "%02X:%02X:%02X:%02X:%02X:%02X", l->peer.addr[0], l->peer.addr[1],
             l->peer.addr[2], l->peer.addr[3], l->peer.addr[4], l->peer.addr[5]);
}

/* ---- events ---------------------------------------------------------------------- */

/* The owner's callback, with the barrier of end_owner: the pointer is read and
   the owner's count raised in one critical section, so a callback that
   end_owner did not null is counted before it can look at the count. The count
   is by the owner's name, in a table of its own (2026-12-30): two callbacks at
   once, or a slot that is reused while an owner's callback still runs, never
   hide one owner's callback from its barrier. */
static void cb_leave(const char *owner)
{
    blm_cen_lock();
    blm_cbt_leave(&s_cbt, owner);
    blm_cen_unlock();
}

unsigned blm_cen_cb_busy(const char *owner)
{
    unsigned n;

    blm_cen_lock();
    n = blm_cbt_busy(&s_cbt, owner);
    blm_cen_unlock();
    return n;
}

/* @p last: the slot is free before the owner hears of it (it may connect again
   at once) */
static void emit(blm_cen_link_t *l, ble_manager_cev_t *ev, bool last)
{
    ble_manager_cev_cb_t cb;
    void *ctx;
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    bool lost = false;

    ev->link = (uint8_t)(l->idx + 1);
    blm_cen_lock();
    cb = l->cb;
    ctx = l->ctx;
    strlcpy(owner, l->owner, sizeof(owner));

    if (cb != NULL && !blm_cbt_enter(&s_cbt, owner))
    {
        cb = NULL;                      /* cannot happen: more owners than links */
        lost = true;
    }

    if (last)
    {
        l->state = BLM_CL_FREE;
        l->ending = false;
        l->cb = NULL;
        l->owner[0] = '\0';
        l->gen++;
    }

    blm_cen_unlock();

    if (lost)
    {
        /* 2026-12-30: never silent, the owner misses an event */
        ESP_LOGE(TAG, "central link %u: event %d of %s dropped (callback table full)",
                 (unsigned)ev->link, (int)ev->kind, owner);
    }

    if (cb != NULL)
    {
        cb(ev, ctx);
        cb_leave(owner);
    }
}

void blm_cen_emit(blm_cen_link_t *l, ble_manager_cev_t *ev)
{
    emit(l, ev, false);
}

void blm_cen_emit_free(blm_cen_link_t *l, ble_manager_cev_t *ev)
{
    emit(l, ev, true);
}

static void kick_fn(struct ble_npl_event *ev)
{
    (void)ev;
    blm_cen_gatt_pump();
}

static void rpc_fn(struct ble_npl_event *ev)
{
    void (*fn)(void *);
    uint8_t local[sizeof(s_rpc_arg)];

    (void)ev;

    if (!blm_rpc_start(&s_rpc))
    {
        return;                         /* its caller took it back */
    }

    fn = s_rpc_fn;                      /* the caller may go on (and be followed) */
    memcpy(local, s_rpc_arg, sizeof(local));
    fn(local);
    blm_rpc_finish(&s_rpc);
}

void blm_cen_kick_enable(bool on)
{
    if (on)
    {
        ble_npl_event_init(&s_kick_ev, kick_fn, NULL);
        ble_npl_event_init(&s_rpc_ev, rpc_fn, NULL);

        if (s_rpc_mtx == NULL)
        {
            s_rpc_mtx = xSemaphoreCreateMutexStatic(&s_rpc_mtx_buf);
        }
    }

    s_kick_ready = on;
}

/* run @p fn on the host task (2026-12-30): the forced end of links must not
   race the requests the host task is running on them. The mutex is given back
   on every path. A call that did not start in time is taken back (it never
   runs); one that started is waited for, 5 s more, and is never run a second
   time from here. */
#define RPC_STARTED_WAIT_MS 5000

static bool rpc_wait(uint32_t ms)
{
    for (uint32_t t = 0; t < ms; t += 10)
    {
        if (blm_rpc_state(&s_rpc) == BLM_RPC_DONE)
        {
            return true;
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }

    return blm_rpc_state(&s_rpc) == BLM_RPC_DONE;
}

blm_run_t blm_cen_on_host(void (*fn)(void *), const void *arg, size_t n, uint32_t wait_ms)
{
    uint8_t local[sizeof(s_rpc_arg)];
    blm_run_t out = BLM_RUN_DONE;

    if (n > sizeof(s_rpc_arg))
    {
        return BLM_RUN_NEVER;
    }

    if (blm_gatt_on_host_task())
    {
        memcpy(local, arg, n);
        fn(local);
        return BLM_RUN_DONE;
    }

    if (!s_kick_ready || s_rpc_mtx == NULL)
    {
        return BLM_RUN_NEVER;           /* the host task serves no call */
    }

    if (xSemaphoreTake(s_rpc_mtx, pdMS_TO_TICKS(wait_ms)) != pdTRUE)
    {
        return BLM_RUN_BUSY;            /* the holder may be in the host task (2026-12-30) */
    }

    if (blm_rpc_state(&s_rpc) == BLM_RPC_RUNNING)
    {
        xSemaphoreGive(s_rpc_mtx);      /* an earlier call is still in the host task */
        return BLM_RUN_WEDGED;
    }

    s_rpc_fn = fn;
    memset(s_rpc_arg, 0, sizeof(s_rpc_arg));
    memcpy(s_rpc_arg, arg, n);
    blm_rpc_arm(&s_rpc);
    ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_rpc_ev);

    if (!rpc_wait(wait_ms))
    {
        if (blm_rpc_take_back(&s_rpc))
        {
            ble_npl_eventq_remove(nimble_port_get_dflt_eventq(), &s_rpc_ev);
            out = BLM_RUN_BUSY;         /* it did not start, and cannot now */
        }
        else if (!rpc_wait(RPC_STARTED_WAIT_MS))
        {
            ESP_LOGE(TAG, "the host task has not ended a central call in %u s",
                     (unsigned)((wait_ms + RPC_STARTED_WAIT_MS) / 1000));
            out = BLM_RUN_WEDGED;
        }
    }

    xSemaphoreGive(s_rpc_mtx);
    return out;
}

void blm_cen_set_stopping(bool on)
{
    blm_cen_lock();
    s_stopping = on;
    blm_cen_unlock();
}

/* a request was queued: the host task runs it */
static void kick(void)
{
    if (s_kick_ready)
    {
        ble_npl_eventq_put(nimble_port_get_dflt_eventq(), &s_kick_ev);
    }
}

/* ---- the connect ------------------------------------------------------------------- */

static void link_reset(blm_cen_link_t *l)
{
    l->conn = BLE_HS_CONN_HANDLE_NONE;
    l->mtu = 23;
    l->mtu_late = false;
    l->up_ms = 0;
    l->cancelled = false;
    l->cause = 0;
    l->notify_dropped = 0;
    l->busy = false;
    l->phase = 0;
    l->rd_len = 0;
    blm_cq_clear(&l->q);
    blm_dc_clear(&l->dc);
}

static blm_cen_verdict_t verdict_of_connect_rc(int rc)
{
    switch (rc)
    {
        case BLE_HS_ENOTSYNCED:
            return BLM_CEN_E_OFF;

        case BLE_HS_EALREADY:
        case BLE_HS_EBUSY:
            return BLM_CEN_E_BUSY;

        case BLE_HS_ENOMEM:
        case BLE_HS_HCI_ERR(BLE_ERR_MEM_CAPACITY):
        case BLE_HS_HCI_ERR(BLE_ERR_CONN_LIMIT):
            return BLM_CEN_E_NO_ROOM;

        default:
            return BLM_CEN_E_OTHER;
    }
}

esp_err_t ble_manager_central_connect(const char *owner, const ble_manager_peer_t *p,
                                      uint16_t timeout_ms, uint16_t mtu,
                                      ble_manager_cev_cb_t cb, void *ctx,
                                      uint8_t *link_out, char *why)
{
    const blm_ram_cfg_t *ram = blm_ctrl_applied();
    blm_cen_req_t r =
    {
        .owner = owner, .peer = p, .have_cb = (cb != NULL && link_out != NULL),
        .timeout_ms = timeout_ms, .mtu = mtu,
        .max_act = ram != NULL ? ram->max_act : 0,
    };
    blm_cen_link_t *l = NULL;
    blm_cen_verdict_t v;

    r.ready = ble_manager_is_ready();
    blm_cen_lock();
    r.ready = r.ready && !s_stopping;

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (s_links[i].state == BLM_CL_FREE)
        {
            l = (l == NULL) ? &s_links[i] : l;
            continue;
        }

        r.held++;
        r.connecting = r.connecting || s_links[i].state == BLM_CL_CONNECTING;

        if (p != NULL && memcmp(s_links[i].peer.addr, p->addr, 6) == 0 &&
            s_links[i].peer.addr_type == p->addr_type)
        {
            r.same_addr = true;
        }
    }

    v = blm_cen_check_connect(&r);

    if (v == BLM_CEN_OK && l != NULL)
    {
        l->state = BLM_CL_CONNECTING;
        l->ending = false;
        l->cb = cb;
        l->ctx = ctx;
        l->peer = *p;
        strlcpy(l->owner, owner, sizeof(l->owner));
    }
    else if (v == BLM_CEN_OK)
    {
        v = BLM_CEN_E_FULL;
    }

    blm_cen_unlock();

    if (v != BLM_CEN_OK)
    {
        return refuse(why, v);
    }

    link_reset(l);

    ble_addr_t a = { .type = p->addr_type };

    for (int i = 0; i < 6; i++)
    {
        a.val[5 - i] = p->addr[i];          /* NimBLE is little endian */
    }

    blm_scan_pause();                       /* NimBLE refuses a connect during a scan */

    int rc = ble_gap_connect(BLE_OWN_ADDR_PUBLIC, &a, timeout_ms, NULL,
                             blm_cen_gap_event, (void *)blm_cen_token(l));

    if (rc != 0)
    {
        blm_cen_lock();
        l->state = BLM_CL_FREE;
        l->cb = NULL;
        l->owner[0] = '\0';
        l->gen++;
        blm_cen_unlock();
        blm_scan_resume();
        ESP_LOGW(TAG, "central connect for %s refused by the host (rc %d)", owner, rc);
        v = verdict_of_connect_rc(rc);
        return v == BLM_CEN_E_OTHER ? refuse_rc(why, rc) : refuse(why, v);
    }

    *link_out = (uint8_t)(l->idx + 1);

    char text[18];

    blm_cen_addr_text(l, text, sizeof(text));
    ESP_LOGD(TAG, "central link %u: connecting to %s (%s)", (unsigned)*link_out, text,
             p->addr_type == 0 ? "public" : "random");
    return ESP_OK;
}

/* ---- ending links --------------------------------------------------------------------- */

/* asks the host to end a link: a connect in progress is cancelled. The event
   that follows (FAILED or DOWN) frees the slot */
int blm_cen_end_link(blm_cen_link_t *l)
{
    uint8_t st;
    uint16_t conn;
    uintptr_t tok;

    blm_cen_lock();
    st = l->state;
    conn = l->conn;
    tok = blm_cen_token(l);             /* this use of the slot (2026-12-30) */
    l->ending = true;                   /* no new request, none is started */

    if (st == BLM_CL_CONNECTING)
    {
        l->cancelled = true;
    }

    blm_cen_unlock();

    int rc = 0;

    if (st == BLM_CL_CONNECTING)
    {
        rc = ble_gap_conn_cancel();
    }
    else if (st == BLM_CL_MTU || st == BLM_CL_UP)
    {
        rc = ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
    }

    /* the host could not end it, and says nothing is under way already (EALREADY)
       or that there is no such connection (ENOTCONN: its event is coming or was
       given): nothing more. Any other answer would leave the link frozen, with
       no event to come: it is freed by force on the host task (2026-12-30) */
    if (rc != 0 && rc != BLE_HS_EALREADY && rc != BLE_HS_ENOTCONN)
    {
        ESP_LOGW(TAG, "central link %u: the host could not end it (rc %d): freed",
                 (unsigned)(l->idx + 1), rc);
        blm_cen_force_link(tok, st == BLM_CL_CONNECTING ? BLE_MANAGER_CERR_CANCELLED : 0);
        rc = 0;
    }

    return rc;
}

/* the link @p link if @p owner holds it, else NULL (under the lock): a link
   number is reused at once, and a late event of one owner must never let it
   reach another's link */
static blm_cen_link_t *link_of_owner(const char *owner, uint8_t link)
{
    blm_cen_link_t *l = (link >= 1 && link <= BLE_MANAGER_CENTRAL_MAX) ? &s_links[link - 1]
                                                                       : NULL;

    if (l == NULL || l->state == BLM_CL_FREE || !blm_cen_owner_matches(l->owner, owner))
    {
        return NULL;
    }

    return l;
}

esp_err_t ble_manager_central_disconnect(const char *owner, uint8_t link, char *why)
{
    blm_cen_lock();

    blm_cen_link_t *l = link_of_owner(owner, link);

    blm_cen_unlock();

    if (l == NULL)
    {
        return refuse(why, BLM_CEN_E_LINK);
    }

    int rc = blm_cen_end_link(l);

    if (rc != 0 && rc != BLE_HS_EALREADY && rc != BLE_HS_ENOTCONN)
    {
        return refuse_rc(why, rc);
    }

    return ESP_OK;
}

/* ---- the requests of the public API ---------------------------------------------------- */

static esp_err_t queue_op(const char *owner, uint8_t link, blm_cen_op_t *h,
                          const uint8_t svc[16], const uint8_t chr[16], const uint8_t *d,
                          uint32_t *op_out, char *why)
{
    blm_cen_link_t *l = NULL;
    blm_cen_opreq_t r =
    {
        .uuids = (svc != NULL && chr != NULL && op_out != NULL), .kind = h->kind,
        .n = h->len, .data_given = (d != NULL), .response = h->response,
    };
    blm_cen_verdict_t v;

    if (r.uuids)
    {
        memcpy(h->svc, svc, 16);
        memcpy(h->chr, chr, 16);
    }

    blm_cen_lock();
    l = link_of_owner(owner, link);
    r.link_open = (l != NULL);
    r.up = r.link_open && l->state == BLM_CL_UP && !l->ending;
    r.queued = r.link_open ? blm_cq_count(&l->q) : 0;
    r.mtu = r.link_open ? l->mtu : 0;
    v = blm_cen_check_op(&r);

    if (v == BLM_CEN_OK)
    {
        h->op = blm_cen_next_op(&s_op_ctr);
        (void)blm_cq_push(&l->q, h, d);
        *op_out = h->op;
    }

    blm_cen_unlock();

    if (v != BLM_CEN_OK)
    {
        return refuse(why, v);
    }

    kick();
    return ESP_OK;
}

esp_err_t ble_manager_central_read(const char *owner, uint8_t link, const uint8_t svc[16],
                                   const uint8_t chr[16], uint32_t *op_out, char *why)
{
    blm_cen_op_t h = { .kind = BLM_OP_READ };

    return queue_op(owner, link, &h, svc, chr, NULL, op_out, why);
}

esp_err_t ble_manager_central_write(const char *owner, uint8_t link, const uint8_t svc[16],
                                    const uint8_t chr[16], const uint8_t *d,
                                    size_t n, bool response, uint32_t *op_out, char *why)
{
    blm_cen_op_t h = { .kind = BLM_OP_WRITE, .response = response };

    h.len = (uint16_t)(n > 0xFFFF ? 0xFFFF : n);    /* the check refuses it */
    return queue_op(owner, link, &h, svc, chr, d, op_out, why);
}

esp_err_t ble_manager_central_subscribe(const char *owner, uint8_t link, const uint8_t svc[16],
                                        const uint8_t chr[16], bool on,
                                        uint32_t *op_out, char *why)
{
    blm_cen_op_t h = { .kind = BLM_OP_SUBSCRIBE, .on = on };

    return queue_op(owner, link, &h, svc, chr, NULL, op_out, why);
}

