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
 * @file ble_manager_central_store.c
 * @brief Nothing of a central link ever lands in the bond store (2026-12-30).
 *        A central link never pairs, but as the master NimBLE answers a
 *        device's Security Request with Just Works by itself, and the keys are
 *        stored after the encryption change, before our GAP callback has
 *        ended the link. Two guards on the host's store callbacks:
 *
 *        - the write callback refuses to write our keys, its keys, a CCCD or
 *          its supported features for a peer that is a central link's and has
 *          no bond yet (matched by the identity and the over-the-air address of
 *          the connection: the bond is stored under the identity address once
 *          the keys are known, which the address we connected to need not be;
 *          the write call gives an address, no connection handle, so a bond
 *          that exists already, a phone's too, is never touched);
 *        - the status callback refuses BLE_STORE_EVENT_FULL for a central link,
 *          so a full store (3 phones) never evicts a phone's bond to make room
 *          for one that is not kept.
 *
 *        The host sets the store callbacks at every start (ble_store_config_
 *        init), so on_sync puts the guard on again; the callbacks it replaced
 *        are called for everything else. Pure rules: blm_cen_store_*_act.
 */
#include <string.h>

#include "host/ble_hs.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

static ble_store_write_fn *s_real_write;
static ble_store_status_fn *s_real_status;

static bool is_central_conn(uint16_t conn)
{
    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        const blm_cen_link_t *l = blm_cen_link_at((uint8_t)i);

        if (l->state != BLM_CL_FREE && l->conn == conn && conn != BLE_HS_CONN_HANDLE_NONE)
        {
            return true;
        }
    }

    return false;
}

/* @p peer is the address of a central link's connection (identity or ota) */
static bool is_central_peer(const ble_addr_t *peer)
{
    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        const blm_cen_link_t *l = blm_cen_link_at((uint8_t)i);
        struct ble_gap_conn_desc d;

        if (l->state == BLM_CL_FREE || l->conn == BLE_HS_CONN_HANDLE_NONE)
        {
            continue;
        }

        /* called with the host's lock held: its mutex is recursive */
        if (ble_gap_conn_find(l->conn, &d) == 0 &&
            (ble_addr_cmp(peer, &d.peer_id_addr) == 0 ||
             ble_addr_cmp(peer, &d.peer_ota_addr) == 0))
        {
            return true;
        }
    }

    return false;
}

/* a bond of @p peer exists already (a phone's too, which is also a central
   link's identity): it is left as it is (2026-12-30) */
static bool bonded_already(const ble_addr_t *peer)
{
    struct ble_store_key_sec key;
    struct ble_store_value_sec val;

    memset(&key, 0, sizeof(key));
    key.peer_addr = *peer;
    key.idx = 0;
    return ble_store_read_peer_sec(&key, &val) == 0;
}

static int guard_write(int obj_type, const union ble_store_value *val)
{
    const ble_addr_t *peer = NULL;

    switch (obj_type)
    {
        case BLE_STORE_OBJ_TYPE_OUR_SEC:
        case BLE_STORE_OBJ_TYPE_PEER_SEC:
            peer = &val->sec.peer_addr;
            break;

        case BLE_STORE_OBJ_TYPE_CCCD:
            peer = &val->cccd.peer_addr;
            break;

        case BLE_STORE_OBJ_TYPE_CSFC:
            peer = &val->csfc.peer_addr;
            break;

        default:
            break;
    }

    /* the store's write calls give an address only (no connection handle), so a
       record is refused while the address is a central link's and no bond of it
       exists; the status callback below does get the connection's handle */
    bool central = peer != NULL && is_central_peer(peer);

    if (blm_cen_store_write_act(peer != NULL, central, central && bonded_already(peer)) ==
        BLM_STORE_REFUSE)
    {
        return BLE_HS_ESTORE_FAIL;
    }

    return s_real_write(obj_type, val);
}

static int guard_status(struct ble_store_status_event *event, void *arg)
{
    if (event->event_code == BLE_STORE_EVENT_FULL &&
        blm_cen_store_full_act(is_central_conn(event->full.conn_handle)) == BLM_STORE_REFUSE)
    {
        return BLE_HS_ESTORE_FAIL;      /* no eviction: the record is not kept */
    }

    return s_real_status(event, arg);
}

void blm_central_store_guard(void)
{
    if (ble_hs_cfg.store_write_cb != NULL && ble_hs_cfg.store_write_cb != guard_write)
    {
        s_real_write = ble_hs_cfg.store_write_cb;
        ble_hs_cfg.store_write_cb = guard_write;
    }

    if (ble_hs_cfg.store_status_cb != NULL && ble_hs_cfg.store_status_cb != guard_status)
    {
        s_real_status = ble_hs_cfg.store_status_cb;
        ble_hs_cfg.store_status_cb = guard_status;
    }
}
