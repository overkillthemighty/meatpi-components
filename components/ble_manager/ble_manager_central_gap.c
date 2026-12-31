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
 * @file ble_manager_central_gap.c
 * @brief The central's GAP events (2026-12-30), on the host task: a link's
 *        connect and disconnect, the MTU exchange that makes it "up", the
 *        notifications (handed to ble_manager_central_gatt.c) and the refusal
 *        of every step of a pairing: a link never pairs and never bonds, the
 *        device that asks to has the link ended, and nothing of it is kept:
 *        ble_manager_central_store.c refuses every write of the bond store
 *        for a central link's peer. Not the phone link's callback
 *        (ble_manager_gatt_nimble.c), which these links never reach.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "host/ble_hs.h"
#include "nimble/nimble_npl.h"
#include "nimble/nimble_port.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

static const char *TAG = "ble_manager";

/* ---- the link's GAP events (host task) ---------------------------------------------------- */

/* the MTU exchange's timeout (2026-12-30): a device that never answers the
   exchange must not leave the link waiting; the callout runs on the host task */
static struct ble_npl_callout s_mtu_co[BLE_MANAGER_CENTRAL_MAX];
/* written on the host task (init) and by blm_cen_mtu_timers_down() (host parked), read
   by a forced end on any task: atomic (2026-12-30) */
static bool s_mtu_co_ready[BLE_MANAGER_CENTRAL_MAX];

static bool co_ready(uint8_t idx)
{
    return __atomic_load_n(&s_mtu_co_ready[idx], __ATOMIC_ACQUIRE);
}

static void link_up(blm_cen_link_t *l, uint16_t mtu)
{
    ble_manager_cev_t ev = { .kind = BLE_MANAGER_CEV_UP, .mtu = mtu };
    bool go;

    blm_cen_lock();
    go = l->state == BLM_CL_MTU && !l->ending;

    if (go)
    {
        l->mtu = mtu;
        l->up_ms = blm_cen_now_ms();
        l->state = BLM_CL_UP;
    }

    blm_cen_unlock();

    if (co_ready(l->idx))
    {
        ble_npl_callout_stop(&s_mtu_co[l->idx]);
    }

    if (go)
    {
        ESP_LOGI(TAG, "central link %u up for %s (MTU %u)", (unsigned)(l->idx + 1),
                 l->owner, (unsigned)mtu);
        blm_cen_emit(l, &ev);
    }
}

static int mtu_done(uint16_t conn, const struct ble_gatt_error *err, uint16_t mtu, void *arg)
{
    blm_cen_link_t *l = blm_cen_link_of((uintptr_t)arg);

    if (l != NULL && l->conn == conn && blm_cen_mtu_result_ok(l->mtu_late))
    {
        /* 2026-12-30: a lost link fails the exchange before the disconnect event:
           no UP then; on_disconnect (state still MTU) reports the failed connect */
        if (err->status != 0 && blm_cen_mtu_err_is_link_loss(err->status))
        {
            return 0;
        }

        link_up(l, err->status == 0 ? mtu : ble_att_mtu(conn));
    }

    return 0;
}

static void mtu_timeout(struct ble_npl_event *ev)
{
    blm_cen_link_t *l = blm_cen_link_of((uintptr_t)ble_npl_event_get_arg(ev));

    if (l != NULL &&
        blm_cen_mtu_timeout_act(l->state == BLM_CL_MTU, l->ending) == BLM_MTU_FAIL)
    {
        char text[18];

        /* no UP with an exchange outstanding: the link ends and the owner hears
           FAILED "timeout" (the disconnect event delivers it, with this cause) */
        blm_cen_lock();
        l->mtu_late = true;             /* a late result of the exchange is ignored */

        if (l->cause == 0)
        {
            l->cause = BLE_MANAGER_CERR_TIMEOUT;
        }

        blm_cen_unlock();

        blm_cen_addr_text(l, text, sizeof(text));
        ESP_LOGI(TAG, "central link %u: no answer to the MTU exchange", (unsigned)(l->idx + 1));
        ESP_LOGD(TAG, "central link to %s: no answer to the MTU exchange", text);
        (void)blm_cen_end_link(l);
    }
}

/* a timer is stopped (a forced end, any task). Never deinitialised here: its
   event may be queued or firing, and the NPL port frees the event with it
   (2026-12-30) */
void blm_cen_mtu_timer_stop(uint8_t idx)
{
    if (idx < BLE_MANAGER_CENTRAL_MAX && co_ready(idx))
    {
        ble_npl_callout_stop(&s_mtu_co[idx]);
    }
}

/* the one place the callouts are deinitialised (2026-12-30): after
   nimble_port_stop() and the host task's park (no event queued or firing), before
   nimble_port_deinit() frees the NPL pool they were made in. They are made again
   on next use */
void blm_cen_mtu_timers_down(void)
{
    for (uint8_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (co_ready(i))
        {
            ble_npl_callout_stop(&s_mtu_co[i]);
            ble_npl_callout_deinit(&s_mtu_co[i]);
            memset(&s_mtu_co[i], 0, sizeof(s_mtu_co[i]));
            __atomic_store_n(&s_mtu_co_ready[i], false, __ATOMIC_RELEASE);
        }
    }
}

/* 3 s after the connect event (2026-12-30) */
static void mtu_timer_start(blm_cen_link_t *l)
{
    struct ble_npl_callout *co = &s_mtu_co[l->idx];

    if (!co_ready(l->idx))
    {
        ble_npl_callout_init(co, nimble_port_get_dflt_eventq(), mtu_timeout,
                             (void *)blm_cen_token(l));
        __atomic_store_n(&s_mtu_co_ready[l->idx], true, __ATOMIC_RELEASE);
    }

    /* the token changes with each use of the slot */
    ble_npl_callout_set_arg(co, (void *)blm_cen_token(l));
    (void)ble_npl_callout_reset(co, ble_npl_time_ms_to_ticks32(BLM_CEN_MTU_TIMEOUT_MS));
}

static void on_connect(blm_cen_link_t *l, int status, uint16_t conn)
{
    ble_manager_cev_t ev = { .kind = BLE_MANAGER_CEV_FAILED };
    char text[18];

    blm_scan_resume();                  /* the connect is over, either way */

    if (status != 0)
    {
        /* a host that is resetting or stopping fails the connect itself: that is
           "bluetooth_off" (2026-12-30), not a failure of the device */
        if (l->cause != 0)
        {
            ev.status = l->cause;
        }
        else if (!ble_hs_synced())
        {
            ev.status = BLE_MANAGER_CERR_BT_OFF;
        }
        else
        {
            ev.status = l->cancelled ? BLE_MANAGER_CERR_CANCELLED
                                     : blm_cen_connect_status(status);
        }

        ev.reason = blm_cen_hci_reason(status, 0);
        ESP_LOGI(TAG, "central link %u for %s failed: %s (status 0x%x)",
                 (unsigned)(l->idx + 1), l->owner, blm_cen_status_text(ev.status),
                 (unsigned)status);
        blm_cen_emit_free(l, &ev);
        return;
    }

    blm_cen_lock();
    l->conn = conn;
    l->state = BLM_CL_MTU;
    blm_cen_unlock();

    blm_cen_addr_text(l, text, sizeof(text));
    ESP_LOGD(TAG, "central link %u: connected to %s", (unsigned)(l->idx + 1), text);

    if (l->ending || l->cancelled)
    {
        (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        return;
    }

    int rc = ble_gattc_exchange_mtu(conn, mtu_done, (void *)blm_cen_token(l));

    if (rc != 0)
    {
        link_up(l, ble_att_mtu(conn));   /* e.g. the device asked first */
        return;
    }

    mtu_timer_start(l);
}

static void on_disconnect(blm_cen_link_t *l, int reason)
{
    ble_manager_cev_t ev = { .reason = blm_cen_hci_reason(reason, BLM_CEN_REASON_LOCAL) };
    bool was_up = l->state == BLM_CL_UP;
    uint32_t secs = was_up ? (blm_cen_now_ms() - l->up_ms) / 1000 : 0;

    /* the link is over: no request starts on it any more (2026-12-30), and a
       host that reset or stopped says so (its events come before on_reset) */
    blm_cen_lock();
    l->ending = true;

    if (l->cause == 0 && !ble_hs_synced())
    {
        l->cause = BLE_MANAGER_CERR_BT_OFF;
    }

    blm_cen_unlock();

    if (co_ready(l->idx))
    {
        ble_npl_callout_stop(&s_mtu_co[l->idx]);
    }

    ESP_LOGI(TAG, "central link %u ended (reason 0x%02x%s%s) after %u s",
             (unsigned)(l->idx + 1), (unsigned)ev.reason, l->cause != 0 ? ", " : "",
             blm_cen_status_text(l->cause), (unsigned)secs);

    if (was_up)
    {
        blm_cen_gatt_fail_all(l, l->cause != 0 ? l->cause : BLE_MANAGER_CERR_DISCONNECTED);
        ev.kind = BLE_MANAGER_CEV_DOWN;
        ev.status = l->cause;
    }
    else
    {
        ev.kind = BLE_MANAGER_CEV_FAILED;
        ev.status = l->cancelled ? BLE_MANAGER_CERR_CANCELLED
                                 : (l->cause != 0 ? l->cause : BLE_MANAGER_CERR_CONNECT);
    }

    blm_cen_emit_free(l, &ev);
}

/* The device wants to pair (a security request starts a pairing in the host
   by itself, a passkey or an encryption change are its steps): no. The link
   ends (the bond store takes nothing of it: ble_manager_central_store.c). */
static void refuse_pairing(blm_cen_link_t *l, uint16_t conn)
{
    char text[18];
    bool first;

    blm_cen_lock();
    first = (l->cause == 0);

    if (first)
    {
        l->cause = BLE_MANAGER_CERR_PAIRING;
    }

    blm_cen_unlock();

    if (!first)
    {
        return;
    }

    blm_cen_addr_text(l, text, sizeof(text));
    ESP_LOGW(TAG, "central link to %s ended: the device asked to pair (not supported)", text);
    (void)ble_gap_terminate(conn, BLE_ERR_AUTH_FAIL);
}

int blm_cen_gap_event(struct ble_gap_event *event, void *arg)
{
    blm_cen_link_t *l = blm_cen_link_of((uintptr_t)arg);

    if (l == NULL)
    {
        /* a link the table let go (a forced end): never keep it */
        if (event->type == BLE_GAP_EVENT_CONNECT && event->connect.status == 0)
        {
            (void)ble_gap_terminate(event->connect.conn_handle, BLE_ERR_REM_USER_CONN_TERM);
        }

        return 0;
    }

    switch (event->type)
    {
        case BLE_GAP_EVENT_CONNECT:
            on_connect(l, event->connect.status, event->connect.conn_handle);
            break;

        case BLE_GAP_EVENT_DISCONNECT:
            on_disconnect(l, event->disconnect.reason);
            break;

        case BLE_GAP_EVENT_MTU:
            if (l->state == BLM_CL_UP && blm_cen_mtu_result_ok(l->mtu_late))
            {
                l->mtu = event->mtu.value;
            }
            break;

        case BLE_GAP_EVENT_NOTIFY_RX:
            blm_cen_gatt_notify(l, event->notify_rx.attr_handle, event->notify_rx.om);
            break;

        case BLE_GAP_EVENT_ENC_CHANGE:
            refuse_pairing(l, event->enc_change.conn_handle);
            break;

        case BLE_GAP_EVENT_PASSKEY_ACTION:
            refuse_pairing(l, event->passkey.conn_handle);
            return BLE_HS_EREJECT;

        case BLE_GAP_EVENT_REPEAT_PAIRING:
            /* a bond we hold of this peer stays: the answer is no */
            refuse_pairing(l, event->repeat_pairing.conn_handle);
            return BLE_GAP_REPEAT_PAIRING_IGNORE;

        default:
            break;
    }

    return 0;
}
