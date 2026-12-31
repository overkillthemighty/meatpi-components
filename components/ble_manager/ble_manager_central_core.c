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
 * @file ble_manager_central_core.c
 * @brief PURE: the central's judgement (2026-12-30). Which request is
 *        refused and with what sentence and error code, the words of an
 *        event's status, the request queue of a link, the cache of what
 *        discovery found, the plan of what a request needs next, and the
 *        decisions of pausing the scan arbiter's scan for a connect. No
 *        stack: host-tested (test_central.c). The links themselves, which
 *        talk to NimBLE, are ble_manager_central.c and
 *        ble_manager_central_gatt.c.
 */
#include <stdio.h>
#include <string.h>

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

#define STR_(x) #x
#define STR(x)  STR_(x)

/* the sentences are the contract with the bindings: they pass them on */
#define S_OWNER   "a Bluetooth connection needs an owner name"
#define S_CB      "a Bluetooth connection needs an event callback and a link number to fill"
#define S_PEER    "a Bluetooth connection needs a device address"
#define S_ATYPE   "the Bluetooth address type must be 0 (public) or 1 (random)"
#define S_TIMEOUT "connect timeout_ms must be 1000..10000"
#define S_MTU     "connect mtu must be 23..247"
#define S_OFF     "Bluetooth is off or not ready"
#define S_PROFILE "connections need the full Bluetooth RAM profile (Bluetooth settings)"
#define S_SAME    "a Bluetooth connection to that device is open already"
#define S_FULL    STR(BLE_MANAGER_CENTRAL_MAX) \
                  " Bluetooth connections are open already: the most add-ons can hold"
#define S_BUSY    "another Bluetooth connection is being made: try again in a few seconds"
#define S_NO_ROOM "Bluetooth has no room for another connection (memory profile)"
#define S_LINK    "that Bluetooth connection is not open"
#define S_NOT_UP  "that Bluetooth connection is not up"
#define S_UUID    "a Bluetooth request needs a service and a characteristic uuid"
#define S_QUEUE   STR(BLM_CEN_Q_MAX) \
                  " Bluetooth requests are waiting on this connection already"
#define S_WLEN    "a Bluetooth write is 0..512 bytes with its data"
#define S_NRLEN   "too long to write without response"

blm_cen_verdict_t blm_cen_check_connect(const blm_cen_req_t *r)
{
    if (r->owner == NULL || r->owner[0] == '\0' ||
        strlen(r->owner) >= BLE_MANAGER_SCAN_OWNER_LEN)
    {
        return BLM_CEN_E_OWNER;
    }

    if (!r->have_cb)
    {
        return BLM_CEN_E_CB;
    }

    if (r->peer == NULL)
    {
        return BLM_CEN_E_PEER;
    }

    if (r->peer->addr_type > 1)
    {
        return BLM_CEN_E_ATYPE;
    }

    if (r->timeout_ms < BLM_CEN_TIMEOUT_MIN_MS || r->timeout_ms > BLM_CEN_TIMEOUT_MAX_MS)
    {
        return BLM_CEN_E_TIMEOUT;
    }

    if (r->mtu < BLM_CEN_MTU_MIN || r->mtu > BLM_CEN_MTU_MAX)
    {
        return BLM_CEN_E_MTU;
    }

    if (!r->ready)
    {
        return BLM_CEN_E_OFF;
    }

    if (r->max_act <= BLM_RAM_LEAN_MAX_ACT)
    {
        return BLM_CEN_E_PROFILE;
    }

    if (r->same_addr)
    {
        return BLM_CEN_E_SAME;
    }

    if (r->held >= BLE_MANAGER_CENTRAL_MAX)
    {
        return BLM_CEN_E_FULL;
    }

    return r->connecting ? BLM_CEN_E_BUSY : BLM_CEN_OK;
}

blm_cen_verdict_t blm_cen_check_op(const blm_cen_opreq_t *r)
{
    if (!r->link_open)
    {
        return BLM_CEN_E_LINK;
    }

    if (!r->up)
    {
        return BLM_CEN_E_NOT_UP;
    }

    if (!r->uuids && r->kind != BLM_OP_DISCOVER)
    {
        return BLM_CEN_E_UUID;
    }

    if (r->kind == BLM_OP_WRITE)
    {
        if (r->n > BLM_CEN_VAL_MAX || (r->n > 0 && !r->data_given))
        {
            return BLM_CEN_E_WLEN;
        }

        if (!r->response && r->n + BLM_CEN_ATT_OVERHEAD > r->mtu)
        {
            return BLM_CEN_E_NRLEN;
        }
    }

    return (r->queued >= BLM_CEN_Q_MAX) ? BLM_CEN_E_QUEUE : BLM_CEN_OK;
}

const char *blm_cen_sentence(blm_cen_verdict_t v)
{
    switch (v)
    {
        case BLM_CEN_E_OWNER:   return S_OWNER;
        case BLM_CEN_E_CB:      return S_CB;
        case BLM_CEN_E_PEER:    return S_PEER;
        case BLM_CEN_E_ATYPE:   return S_ATYPE;
        case BLM_CEN_E_TIMEOUT: return S_TIMEOUT;
        case BLM_CEN_E_MTU:     return S_MTU;
        case BLM_CEN_E_OFF:     return S_OFF;
        case BLM_CEN_E_PROFILE: return S_PROFILE;
        case BLM_CEN_E_SAME:    return S_SAME;
        case BLM_CEN_E_FULL:    return S_FULL;
        case BLM_CEN_E_BUSY:    return S_BUSY;
        case BLM_CEN_E_NO_ROOM: return S_NO_ROOM;
        case BLM_CEN_E_LINK:    return S_LINK;
        case BLM_CEN_E_NOT_UP:  return S_NOT_UP;
        case BLM_CEN_E_UUID:    return S_UUID;
        case BLM_CEN_E_QUEUE:   return S_QUEUE;
        case BLM_CEN_E_WLEN:    return S_WLEN;
        case BLM_CEN_E_NRLEN:   return S_NRLEN;
        default:                return "";
    }
}

void blm_cen_other_sentence(int rc, char *out, size_t cap)
{
    snprintf(out, cap, "the Bluetooth connection could not start (NimBLE error %d)", rc);
}

esp_err_t blm_cen_esp_err(blm_cen_verdict_t v)
{
    switch (v)
    {
        case BLM_CEN_OK:        return ESP_OK;
        case BLM_CEN_E_OWNER:
        case BLM_CEN_E_CB:
        case BLM_CEN_E_PEER:
        case BLM_CEN_E_ATYPE:
        case BLM_CEN_E_TIMEOUT:
        case BLM_CEN_E_MTU:
        case BLM_CEN_E_UUID:    return ESP_ERR_INVALID_ARG;
        case BLM_CEN_E_PROFILE: return ESP_ERR_NOT_SUPPORTED;
        case BLM_CEN_E_FULL:
        case BLM_CEN_E_QUEUE:   return ESP_ERR_NO_MEM;
        case BLM_CEN_E_WLEN:
        case BLM_CEN_E_NRLEN:   return ESP_ERR_INVALID_SIZE;
        case BLM_CEN_E_NO_ROOM:
        case BLM_CEN_E_OTHER:   return ESP_FAIL;
        default:                return ESP_ERR_INVALID_STATE;
    }
}

/* ---- status words -------------------------------------------------------------- */

int blm_cen_status_of_hs(int rc)
{
    if (rc == 0)
    {
        return 0;
    }

    if (rc == BLM_HS_ETIMEOUT)
    {
        return BLE_MANAGER_CERR_TIMEOUT;
    }

    if (rc == BLM_HS_ENOTCONN)
    {
        return BLE_MANAGER_CERR_DISCONNECTED;
    }

    if (rc == BLM_HS_ENOMEM)
    {
        return BLE_MANAGER_CERR_NO_BUFFERS;
    }

    if (rc > BLM_HS_ATT_BASE && rc < BLM_HS_ATT_BASE + 0x100)
    {
        return BLE_MANAGER_CERR_ATT_BASE + (rc - BLM_HS_ATT_BASE);
    }

    return BLE_MANAGER_CERR_FAILED;
}

int blm_cen_connect_status(int rc)
{
    if (rc == BLM_HS_ETIMEOUT)
    {
        return BLE_MANAGER_CERR_TIMEOUT;
    }

    if (rc >= BLM_HS_HCI_BASE && rc < BLM_HS_HCI_BASE + 0x100)
    {
        uint32_t hci = (uint32_t)(rc - BLM_HS_HCI_BASE);

        return (hci == BLM_HCI_MEM_CAPACITY || hci == BLM_HCI_CONN_LIMIT)
               ? BLE_MANAGER_CERR_NO_ROOM : BLE_MANAGER_CERR_CONNECT;
    }

    return BLE_MANAGER_CERR_CONNECT;
}

uint8_t blm_cen_hci_reason(int rc, uint8_t dflt)
{
    if (rc >= BLM_HS_HCI_BASE && rc < BLM_HS_HCI_BASE + 0x100)
    {
        return (uint8_t)(rc - BLM_HS_HCI_BASE);
    }

    return dflt;
}

static const char *att_name(int code)
{
    static const char *const NAMES[] =
    {
        "failed", "invalid_handle", "read_not_permitted", "write_not_permitted",
        "invalid_pdu", "insufficient_authentication", "request_not_supported",
        "invalid_offset", "insufficient_authorization", "prepare_queue_full",
        "attribute_not_found", "attribute_not_long", "insufficient_key_size",
        "invalid_attribute_length", "unlikely_error", "insufficient_encryption",
        "unsupported_group_type", "insufficient_resources",
    };

    if (code >= 0 && code < (int)(sizeof(NAMES) / sizeof(NAMES[0])))
    {
        return NAMES[code];
    }

    return "att_error";
}

const char *blm_cen_status_text(int status)
{
    switch (status)
    {
        case 0:                                return "";
        case BLE_MANAGER_CERR_TIMEOUT:         return "timeout";
        case BLE_MANAGER_CERR_NOT_FOUND:       return "not_found";
        case BLE_MANAGER_CERR_DISCONNECTED:    return "disconnected";
        case BLE_MANAGER_CERR_PAIRING:         return "pairing_refused";
        case BLE_MANAGER_CERR_NO_ROOM:         return "no_room";
        case BLE_MANAGER_CERR_CONNECT:         return "connect_failed";
        case BLE_MANAGER_CERR_BT_OFF:          return "bluetooth_off";
        case BLE_MANAGER_CERR_TOO_MANY:        return "too_many_services";
        case BLE_MANAGER_CERR_NO_BUFFERS:      return "no_buffers";
        case BLE_MANAGER_CERR_CANCELLED:       return "cancelled";
        case BLE_MANAGER_CERR_NOT_SUPPORTED:   return "not_supported";
        default:
            if (status >= BLE_MANAGER_CERR_ATT_BASE &&
                status < BLE_MANAGER_CERR_ATT_BASE + 0x100)
            {
                return att_name(status - BLE_MANAGER_CERR_ATT_BASE);
            }

            return "failed";
    }
}

uint8_t blm_cen_cccd_value(uint8_t props, bool on, bool *ok)
{
    *ok = true;

    if (!on)
    {
        return 0;
    }

    if ((props & BLM_CEN_PROP_NOTIFY) != 0)
    {
        return 1;
    }

    if ((props & BLM_CEN_PROP_INDICATE) != 0)
    {
        return 2;
    }

    *ok = false;
    return 0;
}

/* ---- uuids --------------------------------------------------------------------- */

/* the Bluetooth base 0000xxxx-0000-1000-8000-00805F9B34FB, air order, bytes 0..11 */
static const uint8_t BASE[12] =
{
    0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80, 0x00, 0x10, 0x00, 0x00,
};

bool blm_cen_uuid_expand(const uint8_t *raw, size_t n, uint8_t out[16])
{
    if (raw == NULL || (n != 2 && n != 4 && n != 16))
    {
        return false;
    }

    if (n == 16)
    {
        memcpy(out, raw, 16);
        return true;
    }

    memcpy(out, BASE, sizeof(BASE));
    memset(out + 12, 0, 4);
    memcpy(out + 12, raw, n);
    return true;
}

bool blm_cen_uuid16(const uint8_t u[16], uint16_t *v)
{
    if (memcmp(u, BASE, sizeof(BASE)) != 0 || u[14] != 0 || u[15] != 0)
    {
        return false;
    }

    *v = (uint16_t)(u[12] | (u[13] << 8));
    return true;
}

/* ---- the request queue ------------------------------------------------------------ */

void blm_cq_clear(blm_cen_q_t *q)
{
    q->head = 0;
    q->count = 0;
}

bool blm_cq_push(blm_cen_q_t *q, const blm_cen_op_t *h, const uint8_t *d)
{
    if (q->count >= BLM_CEN_Q_MAX || h->len > BLM_CEN_VAL_MAX)
    {
        return false;
    }

    uint8_t i = (uint8_t)((q->head + q->count) % BLM_CEN_Q_MAX);

    q->e[i] = *h;

    if (d != NULL && h->len > 0)
    {
        memcpy(q->data[i], d, h->len);
    }

    q->count++;
    return true;
}

const blm_cen_op_t *blm_cq_head(const blm_cen_q_t *q)
{
    return q->count > 0 ? &q->e[q->head] : NULL;
}

const uint8_t *blm_cq_head_data(const blm_cen_q_t *q)
{
    return q->data[q->head];
}

void blm_cq_pop(blm_cen_q_t *q)
{
    if (q->count > 0)
    {
        q->head = (uint8_t)((q->head + 1) % BLM_CEN_Q_MAX);
        q->count--;
    }
}

size_t blm_cq_count(const blm_cen_q_t *q)
{
    return q->count;
}

uint32_t blm_cen_next_op(uint32_t *counter)
{
    uint32_t v = ++(*counter);

    if (v == 0)
    {
        v = ++(*counter);
    }

    return v;
}

/* ---- the discovery cache ------------------------------------------------------------ */

void blm_dc_clear(blm_dc_t *dc)
{
    dc->nsvc = 0;
}

int blm_dc_add_svc(blm_dc_t *dc, const uint8_t uuid[16], uint16_t start, uint16_t end)
{
    if (dc->nsvc >= BLM_CEN_SVC_MAX)
    {
        return -1;
    }

    blm_dc_svc_t *s = &dc->svc[dc->nsvc];

    memset(s, 0, sizeof(*s));
    memcpy(s->uuid, uuid, 16);
    s->start = start;
    s->end = end;
    return dc->nsvc++;
}

bool blm_dc_add_chr(blm_dc_svc_t *s, const uint8_t uuid[16], uint16_t def,
                    uint16_t val, uint8_t props)
{
    if (s->nchr >= BLM_CEN_CHR_MAX)
    {
        return false;
    }

    blm_dc_chr_t *c = &s->chr[s->nchr++];

    memset(c, 0, sizeof(*c));
    memcpy(c->uuid, uuid, 16);
    c->def = def;
    c->val = val;
    c->props = props;
    return true;
}

int blm_dc_find_svc(const blm_dc_t *dc, const uint8_t uuid[16])
{
    for (int i = 0; i < dc->nsvc; i++)
    {
        if (memcmp(dc->svc[i].uuid, uuid, 16) == 0)
        {
            return i;
        }
    }

    return -1;
}

int blm_dc_find_chr(const blm_dc_svc_t *s, const uint8_t uuid[16])
{
    for (int i = 0; i < s->nchr; i++)
    {
        if (memcmp(s->chr[i].uuid, uuid, 16) == 0)
        {
            return i;
        }
    }

    return -1;
}

bool blm_dc_find_handle(const blm_dc_t *dc, uint16_t handle, int *svc, int *chr)
{
    for (int i = 0; i < dc->nsvc; i++)
    {
        for (int j = 0; j < dc->svc[i].nchr; j++)
        {
            if (dc->svc[i].chr[j].val == handle)
            {
                *svc = i;
                *chr = j;
                return true;
            }
        }
    }

    return false;
}

static void plan_fail(blm_plan_t *out, int status)
{
    out->kind = BLM_PLAN_FAIL;
    out->status = status;
}

void blm_cen_plan(const blm_dc_t *dc, const blm_cen_op_t *op, blm_plan_t *out)
{
    memset(out, 0, sizeof(*out));

    int si = blm_dc_find_svc(dc, op->svc);

    if (si < 0)
    {
        if (dc->nsvc >= BLM_CEN_SVC_MAX)
        {
            plan_fail(out, BLE_MANAGER_CERR_TOO_MANY);
        }
        else
        {
            out->kind = BLM_PLAN_DISC_SVC;
        }

        return;
    }

    const blm_dc_svc_t *s = &dc->svc[si];

    out->svc = (uint8_t)si;

    if (!s->chrs_done)
    {
        out->kind = BLM_PLAN_DISC_CHR;
        out->start = s->start;
        out->end = s->end;
        return;
    }

    int ci = blm_dc_find_chr(s, op->chr);

    if (ci < 0)
    {
        plan_fail(out, BLE_MANAGER_CERR_NOT_FOUND);
        return;
    }

    const blm_dc_chr_t *c = &s->chr[ci];

    out->chr = (uint8_t)ci;
    out->kind = BLM_PLAN_IO;
    out->handle = c->val;

    if (op->kind != BLM_OP_SUBSCRIBE)
    {
        return;
    }

    bool ok;

    out->cccd_value = blm_cen_cccd_value(c->props, op->on, &ok);

    if (!ok)
    {
        plan_fail(out, BLE_MANAGER_CERR_NOT_SUPPORTED);
        return;
    }

    if (c->cccd != 0)
    {
        out->handle = c->cccd;
        return;
    }

    /* the descriptors lie between this value and the next characteristic */
    uint16_t end = (ci + 1 < s->nchr) ? (uint16_t)(s->chr[ci + 1].def - 1) : s->end;

    if (c->dsc_done || c->val >= end)
    {
        plan_fail(out, BLE_MANAGER_CERR_NOT_FOUND);
        return;
    }

    out->kind = BLM_PLAN_DISC_DSC;
    out->start = c->val;        /* NimBLE asks from start + 1 (2026-12-30) */
    out->end = end;
}

/* ---- the scan's pause for a connect ---------------------------------------------------- */

blm_pause_act_t blm_scan_pause_act(bool scan_on, bool already_paused)
{
    return (scan_on && !already_paused) ? BLM_PAUSE_CANCEL : BLM_PAUSE_NOTHING;
}

blm_resume_act_t blm_scan_resume_act(bool was_paused, bool scan_on)
{
    return (was_paused && scan_on) ? BLM_RESUME_RESTART : BLM_RESUME_NOTHING;
}

bool blm_scan_may_run(bool paused)
{
    return !paused;
}

blm_start_act_t blm_scan_start_act(bool paused)
{
    return blm_scan_may_run(paused) ? BLM_START_NOW : BLM_START_DEFERRED;
}

/* ---- the MTU exchange's timeout ---------------------------------------------------------- */

blm_mtu_act_t blm_cen_mtu_timeout_act(bool waiting, bool ending)
{
    return (waiting && !ending) ? BLM_MTU_FAIL : BLM_MTU_NOTHING;
}

bool blm_cen_mtu_result_ok(bool timed_out)
{
    return !timed_out;
}

bool blm_cen_mtu_err_is_link_loss(int status)
{
    return status == BLM_HS_ENOTCONN || status == BLM_HS_ETIMEOUT;
}

bool blm_cen_owner_matches(const char *link_owner, const char *owner)
{
    return link_owner != NULL && owner != NULL && owner[0] != '\0' &&
           strcmp(link_owner, owner) == 0;
}

bool blm_cen_status_ends_link(int status)
{
    return status == BLE_MANAGER_CERR_DISCONNECTED || status == BLE_MANAGER_CERR_TIMEOUT;
}

blm_store_act_t blm_cen_store_write_act(bool peer_based, bool peer_is_central,
                                        bool already_bonded)
{
    return (peer_based && peer_is_central && !already_bonded) ? BLM_STORE_REFUSE
                                                              : BLM_STORE_PASS;
}

blm_store_act_t blm_cen_store_full_act(bool conn_is_central)
{
    return conn_is_central ? BLM_STORE_REFUSE : BLM_STORE_PASS;
}
