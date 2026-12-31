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
 * @file ble_manager_central_gatt.c
 * @brief The central's requests (2026-12-30), all on the host task: one
 *        request runs at a time per link, taken from the link's queue of 4
 *        (ble_manager_central.c fills it and kicks the host's queue). What a
 *        request needs is planned by the pure layer (blm_cen_plan: the cache
 *        of what discovery found, per link: 4 services of 16
 *        characteristics): the service by uuid, its characteristics, for a
 *        subscribe the CCCD (0x2902) of the characteristic; then the read
 *        (ble_gattc_read_long: values of up to 512 bytes), the write (with
 *        response: write_flat, write_long when the data is longer than the MTU
 *        takes; without: write_no_rsp_flat) or the write of the CCCD. Each
 *        ends with one event for the owner (READ, WRITTEN, SUBSCRIBED). A
 *        notification is matched to its characteristic by value handle.
 *        Callbacks of the host only copy, plan and call the next host
 *        procedure; the owner's callback copies and wakes.
 */
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "host/ble_hs.h"
#include "host/ble_uuid.h"
#include "os/os_mbuf.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

#define LINK(i) blm_cen_link_at((uint8_t)(i))

enum
{
    PH_NONE = 0,
    PH_SVC,             /* looking for the service                      */
    PH_CHR,             /* its characteristics                          */
    PH_DSC,             /* the CCCD                                     */
    PH_IO,              /* the read or write itself                     */
    PH_DSVC,            /* discover: all services (2026-12-31)          */
    PH_DCHR,            /* discover: one service's characteristics      */
};

static const char *TAG = "ble_manager";

/* the host task's one buffer of a notification's value */
static uint8_t s_nbuf[BLM_CEN_VAL_MAX] EXT_RAM_BSS_ATTR;

/* 2026-12-31: a discovery's list, one per link in PSRAM (two links may each run
   one on the host task at once; about 3 KB each) */
static blm_disc_t s_disc[BLE_MANAGER_CENTRAL_MAX] EXT_RAM_BSS_ATTR;

/* ---- uuids between NimBLE and the air order ------------------------------------------ */

static void uuid_to_air(const ble_uuid_any_t *u, uint8_t out[16])
{
    if (u->u.type == BLE_UUID_TYPE_16)
    {
        uint8_t raw[2] = { (uint8_t)u->u16.value, (uint8_t)(u->u16.value >> 8) };

        (void)blm_cen_uuid_expand(raw, sizeof(raw), out);
    }
    else if (u->u.type == BLE_UUID_TYPE_32)
    {
        uint8_t raw[4] = { (uint8_t)u->u32.value, (uint8_t)(u->u32.value >> 8),
                           (uint8_t)(u->u32.value >> 16), (uint8_t)(u->u32.value >> 24) };

        (void)blm_cen_uuid_expand(raw, sizeof(raw), out);
    }
    else
    {
        memcpy(out, u->u128.value, 16);
    }
}

static void uuid_from_air(const uint8_t air[16], ble_uuid_any_t *u)
{
    uint16_t v;

    if (blm_cen_uuid16(air, &v))
    {
        (void)ble_uuid_init_from_buf(u, air + 12, 2);
    }
    else
    {
        (void)ble_uuid_init_from_buf(u, air, 16);
    }
}

/* ---- finishing a request -------------------------------------------------------------- */

static bool head_copy(blm_cen_link_t *l, blm_cen_op_t *out)
{
    bool have;

    blm_cen_lock();
    have = blm_cq_count(&l->q) > 0;

    if (have)
    {
        *out = *blm_cq_head(&l->q);
    }

    blm_cen_unlock();
    return have;
}

/* the oldest request ends with @p status: popped, then its event */
static void complete(blm_cen_link_t *l, int status)
{
    blm_cen_op_t op;
    ble_manager_cev_t ev = { .status = status };

    if (!head_copy(l, &op))
    {
        l->busy = false;
        return;
    }

    switch (op.kind)
    {
        case BLM_OP_READ:
            ev.kind = BLE_MANAGER_CEV_READ;

            if (status == 0)
            {
                ev.data = l->rd;
                ev.len = l->rd_len;
            }
            break;

        case BLM_OP_WRITE:
            ev.kind = BLE_MANAGER_CEV_WRITTEN;
            break;

        case BLM_OP_DISCOVER:
            ev.kind = BLE_MANAGER_CEV_DISCOVERED;

            if (status == 0)
            {
                ev.data = (const uint8_t *)s_disc[l->idx].e;
                ev.len = s_disc[l->idx].n;
                ev.more = s_disc[l->idx].more ? 1 : 0;
            }
            break;

        default:
            ev.kind = BLE_MANAGER_CEV_SUBSCRIBED;
            break;
    }

    ev.op = op.op;
    memcpy(ev.svc, op.svc, 16);
    memcpy(ev.chr, op.chr, 16);
    blm_cen_lock();
    blm_cq_pop(&l->q);

    if (blm_cen_status_ends_link(status))
    {
        /* the link broke or the host's procedure timeout ended it (2026-12-30):
           the next request would be started on a dying connection, hold one of
           the host's procedures for 30 s and end a reused handle. DOWN fails the
           rest of the queue. */
        l->ending = true;
    }

    blm_cen_unlock();
    l->busy = false;
    l->phase = PH_NONE;
    blm_cen_emit(l, &ev);
}

/* ... and the link's next one starts (a host callback ends a request) */
static void finish(blm_cen_link_t *l, int status)
{
    complete(l, status);
    blm_cen_gatt_run(l);        /* not when complete() found the link ending */
}

void blm_cen_gatt_fail_all(blm_cen_link_t *l, int status)
{
    while (true)
    {
        blm_cen_op_t op;

        if (!head_copy(l, &op))
        {
            break;
        }

        complete(l, status);
    }

    l->busy = false;
}

/* a discovery step is done: the plan is made again with what is cached now */
static void step_done(blm_cen_link_t *l)
{
    l->busy = false;
    l->phase = PH_NONE;
    blm_cen_gatt_run(l);
}

/* ---- the host's callbacks ------------------------------------------------------------ */

static blm_cen_link_t *live(uint16_t conn, void *arg, uint8_t phase)
{
    blm_cen_link_t *l = blm_cen_link_of((uintptr_t)arg);

    if (l == NULL || l->conn != conn || !l->busy || l->phase != phase)
    {
        return NULL;
    }

    return l;
}

static int svc_cb(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_svc *svc, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_SVC);

    if (l == NULL)
    {
        return 0;
    }

    if (err->status == 0 && svc != NULL)
    {
        if (!l->tmp_found)
        {
            l->tmp_start = svc->start_handle;
            l->tmp_end = svc->end_handle;
            l->tmp_found = true;
        }

        return 0;
    }

    if (err->status != BLE_HS_EDONE && err->status != 0)
    {
        finish(l, blm_cen_status_of_hs(err->status));
    }
    else if (!l->tmp_found)
    {
        finish(l, BLE_MANAGER_CERR_NOT_FOUND);
    }
    else
    {
        blm_cen_op_t op;

        if (head_copy(l, &op))
        {
            (void)blm_dc_add_svc(&l->dc, op.svc, l->tmp_start, l->tmp_end);
        }

        step_done(l);
    }

    return 0;
}

static int chr_cb(uint16_t conn, const struct ble_gatt_error *err,
                  const struct ble_gatt_chr *chr, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_CHR);

    if (l == NULL)
    {
        return 0;
    }

    if (err->status == 0 && chr != NULL)
    {
        uint8_t air[16];

        uuid_to_air(&chr->uuid, air);
        (void)blm_dc_add_chr(&l->dc.svc[l->cur_svc], air, chr->def_handle,
                             chr->val_handle, chr->properties);
        return 0;
    }

    if (err->status != BLE_HS_EDONE && err->status != 0)
    {
        finish(l, blm_cen_status_of_hs(err->status));
        return 0;
    }

    l->dc.svc[l->cur_svc].chrs_done = true;
    step_done(l);
    return 0;
}

static int dsc_cb(uint16_t conn, const struct ble_gatt_error *err, uint16_t chr_val,
                  const struct ble_gatt_dsc *dsc, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_DSC);
    blm_dc_chr_t *c;

    (void)chr_val;

    if (l == NULL)
    {
        return 0;
    }

    c = &l->dc.svc[l->cur_svc].chr[l->cur_chr];

    if (err->status == 0 && dsc != NULL)
    {
        /* the first CCCD after the value handle (the range ends before the next
           characteristic, so never another one's); a later one is not kept
           (2026-12-30: the last was) */
        if (c->cccd == 0 && dsc->uuid.u.type == BLE_UUID_TYPE_16 &&
            dsc->uuid.u16.value == BLM_CEN_CCCD_UUID)
        {
            c->cccd = dsc->handle;
        }

        return 0;
    }

    if (err->status != BLE_HS_EDONE && err->status != 0)
    {
        finish(l, blm_cen_status_of_hs(err->status));
        return 0;
    }

    c->dsc_done = true;
    step_done(l);
    return 0;
}

/* ---- discovery of everything (2026-12-31): all services, then each one's
   characteristics; the callbacks copy, then ask the next. Past a limit the rest is
   read and dropped (the callback returns 0: the host ends its procedure itself) */

static int dchr_cb(uint16_t conn, const struct ble_gatt_error *err,
                   const struct ble_gatt_chr *chr, void *arg);

static void disc_next(blm_cen_link_t *l)
{
    blm_disc_t *d = &s_disc[l->idx];

    while (l->cur_svc < d->nsvc && blm_disc_open_svc(d, l->cur_svc))
    {
        const blm_disc_svc_t *s = &d->svc[l->cur_svc++];
        int rc;

        if (s->start >= s->end)
        {
            continue;                   /* no attribute but the declaration */
        }

        l->phase = PH_DCHR;
        rc = ble_gattc_disc_all_chrs(l->conn, s->start, s->end, dchr_cb,
                                     (void *)blm_cen_token(l));

        if (rc != 0)
        {
            finish(l, blm_cen_status_of_hs(rc));
        }

        return;
    }

    finish(l, 0);
}

static int dchr_cb(uint16_t conn, const struct ble_gatt_error *err,
                   const struct ble_gatt_chr *chr, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_DCHR);

    if (l == NULL)
    {
        return 0;
    }

    if (err->status == 0 && chr != NULL)
    {
        uint8_t air[16];

        uuid_to_air(&chr->uuid, air);
        (void)blm_disc_add_chr(&s_disc[l->idx], air, chr->properties, chr->val_handle);
    }
    else if (err->status != BLE_HS_EDONE && err->status != 0)
    {
        finish(l, blm_cen_status_of_hs(err->status));
    }
    else
    {
        disc_next(l);
    }

    return 0;
}

static int dsvc_cb(uint16_t conn, const struct ble_gatt_error *err,
                   const struct ble_gatt_svc *svc, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_DSVC);

    if (l == NULL)
    {
        return 0;
    }

    if (err->status == 0 && svc != NULL)
    {
        uint8_t air[16];

        uuid_to_air(&svc->uuid, air);
        (void)blm_disc_add_svc(&s_disc[l->idx], air, svc->start_handle, svc->end_handle);
    }
    else if (err->status != BLE_HS_EDONE && err->status != 0)
    {
        finish(l, blm_cen_status_of_hs(err->status));
    }
    else
    {
        l->cur_svc = 0;
        disc_next(l);
    }

    return 0;
}

static int read_cb(uint16_t conn, const struct ble_gatt_error *err,
                   struct ble_gatt_attr *attr, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_IO);

    if (l == NULL)
    {
        return 0;
    }

    if (err->status == 0 && attr != NULL)
    {
        uint16_t n = OS_MBUF_PKTLEN(attr->om);
        uint16_t room = (uint16_t)(BLM_CEN_VAL_MAX - l->rd_len);

        if (n > room)
        {
            n = room;                   /* a value past 512 bytes is cut */
        }

        (void)os_mbuf_copydata(attr->om, 0, n, l->rd + l->rd_len);
        l->rd_len = (uint16_t)(l->rd_len + n);
        return 0;
    }

    finish(l, (err->status == BLE_HS_EDONE || err->status == 0)
              ? 0 : blm_cen_status_of_hs(err->status));
    return 0;
}

static int write_cb(uint16_t conn, const struct ble_gatt_error *err,
                    struct ble_gatt_attr *attr, void *arg)
{
    blm_cen_link_t *l = live(conn, arg, PH_IO);

    (void)attr;

    if (l == NULL)
    {
        return 0;
    }

    finish(l, (err->status == BLE_HS_EDONE || err->status == 0)
              ? 0 : blm_cen_status_of_hs(err->status));
    return 0;
}

/* ---- starting what the plan says ------------------------------------------------------ */

/* returns true when a host procedure is out (its callback goes on), false when
   the request ended here (its event is given) */
static bool start_io(blm_cen_link_t *l, const blm_cen_op_t *op, const blm_plan_t *pl)
{
    const uintptr_t tok = blm_cen_token(l);
    const uint8_t *data = blm_cq_head_data(&l->q);
    int rc;

    l->busy = true;
    l->phase = PH_IO;

    if (op->kind == BLM_OP_READ)
    {
        l->rd_len = 0;
        rc = ble_gattc_read_long(l->conn, pl->handle, 0, read_cb, (void *)tok);
    }
    else if (op->kind == BLM_OP_SUBSCRIBE)
    {
        uint8_t v[2] = { pl->cccd_value, 0 };

        rc = ble_gattc_write_flat(l->conn, pl->handle, v, sizeof(v), write_cb, (void *)tok);
    }
    else if (!op->response)
    {
        complete(l, blm_cen_status_of_hs(
                 ble_gattc_write_no_rsp_flat(l->conn, pl->handle, data, op->len)));
        return false;
    }
    else if (op->len + BLM_CEN_ATT_OVERHEAD <= l->mtu)
    {
        rc = ble_gattc_write_flat(l->conn, pl->handle, data, op->len, write_cb,
                                  (void *)tok);
    }
    else
    {
        struct os_mbuf *om = ble_hs_mbuf_from_flat(data, op->len);

        if (om == NULL)
        {
            complete(l, BLE_MANAGER_CERR_NO_BUFFERS);
            return false;
        }

        rc = ble_gattc_write_long(l->conn, pl->handle, 0, om, write_cb, (void *)tok);
    }

    if (rc != 0)
    {
        complete(l, blm_cen_status_of_hs(rc));
        return false;
    }

    return true;
}

/* the next request of @p l, as far as the host takes it: false = it ended */
static bool start_next(blm_cen_link_t *l, const blm_cen_op_t *op)
{
    const uintptr_t tok = blm_cen_token(l);
    blm_plan_t pl;
    ble_uuid_any_t u;
    int rc = 0;

    if (op->kind == BLM_OP_DISCOVER)
    {
        l->busy = true;
        l->phase = PH_DSVC;
        blm_disc_clear(&s_disc[l->idx]);
        rc = ble_gattc_disc_all_svcs(l->conn, dsvc_cb, (void *)tok);

        if (rc != 0)
        {
            complete(l, blm_cen_status_of_hs(rc));
            return false;
        }

        return true;
    }

    blm_cen_plan(&l->dc, op, &pl);

    switch (pl.kind)
    {
        case BLM_PLAN_FAIL:
            complete(l, pl.status);
            return false;

        case BLM_PLAN_DISC_SVC:
            l->busy = true;
            l->phase = PH_SVC;
            l->tmp_found = false;
            uuid_from_air(op->svc, &u);
            rc = ble_gattc_disc_svc_by_uuid(l->conn, &u.u, svc_cb, (void *)tok);
            break;

        case BLM_PLAN_DISC_CHR:
            l->busy = true;
            l->phase = PH_CHR;
            l->cur_svc = pl.svc;
            rc = ble_gattc_disc_all_chrs(l->conn, pl.start, pl.end, chr_cb, (void *)tok);
            break;

        case BLM_PLAN_DISC_DSC:
            l->busy = true;
            l->phase = PH_DSC;
            l->cur_svc = pl.svc;
            l->cur_chr = pl.chr;
            rc = ble_gattc_disc_all_dscs(l->conn, pl.start, pl.end, dsc_cb, (void *)tok);
            break;

        default:
            return start_io(l, op, &pl);
    }

    if (rc != 0)
    {
        ESP_LOGD(TAG, "central link %u: host refused a discovery step (%d)",
                 (unsigned)(l->idx + 1), rc);
        complete(l, blm_cen_status_of_hs(rc));
        return false;
    }

    return true;
}

void blm_cen_gatt_run(blm_cen_link_t *l)
{
    while (true)
    {
        blm_cen_op_t op;
        bool go;

        blm_cen_lock();
        go = l->state == BLM_CL_UP && !l->ending && !l->busy && blm_cq_count(&l->q) > 0;
        blm_cen_unlock();

        if (!go || !head_copy(l, &op) || start_next(l, &op))
        {
            return;
        }
    }
}

void blm_cen_gatt_pump(void)
{
    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_gatt_run(LINK(i));
    }
}

/* ---- notifications --------------------------------------------------------------------- */

void blm_cen_gatt_notify(blm_cen_link_t *l, uint16_t handle, struct os_mbuf *om)
{
    ble_manager_cev_t ev = { .kind = BLE_MANAGER_CEV_NOTIFY };
    int si;
    int ci;
    uint16_t n;

    if (l->state != BLM_CL_UP || !blm_dc_find_handle(&l->dc, handle, &si, &ci))
    {
        l->notify_dropped++;
        return;
    }

    n = OS_MBUF_PKTLEN(om);

    if (n > sizeof(s_nbuf))
    {
        n = sizeof(s_nbuf);
    }

    (void)os_mbuf_copydata(om, 0, n, s_nbuf);
    memcpy(ev.svc, l->dc.svc[si].uuid, 16);
    memcpy(ev.chr, l->dc.svc[si].chr[ci].uuid, 16);
    ev.data = s_nbuf;
    ev.len = n;
    blm_cen_emit(l, &ev);
}
