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
 * @file addon_ble_decl.h
 * @brief What an add-on declares it needs from Bluetooth (2026-12-28): the
 *        manifest's `ble` block as parsed (addon_manifest_ble.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

/* what an add-on says it needs from Bluetooth (2026-12-28, addon_manifest_ble.c) */
typedef enum
{
    ADDON_BLE_CONN_NONE = 0,    /* no connections                          */
    ADDON_BLE_CONN_LEASE,       /* connect, read, the firmware ends it     */
    ADDON_BLE_CONN_LONG,        /* stays connected as long as it likes     */
} addon_ble_conn_t;

#define ADDON_BLE_LEASE_MAX_S   60      /* the firmware's cap of lease_s   */
#define ADDON_BLE_EVERY_MAX_S   86400
#define ADDON_BLE_LEASE_DEF_S   20      /* a lease without lease_s (2026-12-30) */
#define ADDON_BLE_EVERY_DEF_S   60

typedef struct
{
    bool     declared;          /* a `ble` block is in the manifest        */
    bool     scan;              /* the block's scan (false when absent)    */
    uint8_t  connect;           /* addon_ble_conn_t                        */
    uint16_t lease_s;           /* 0: not given                            */
    uint32_t every_s;           /* 0: not given; up to 86400 (2026-12-30)  */
} addon_ble_decl_t;

/* 2026-12-31 (device picker): a `ble_device` setting and the filter its Find
   device button lists by. Kept per add-on in a small array of the hooks (not
   in every setting declaration): the setting's index, the name prefix, and up
   to four service UUIDs as on the air (the layout of addon_uuid_t). */
#define ADDON_PICK_PER_ADDON    4       /* ble_device settings of one add-on  */
#define ADDON_PICK_PREFIX_MAX   15      /* the filter's name prefix            */
#define ADDON_PICK_UUIDS_MAX    4

typedef struct
{
    uint8_t setting;                    /* index in the add-on's settings      */
    uint8_t prefix_len;                 /* 0: any name                         */
    uint8_t n_uuids;                    /* 0: any service                      */
    char    prefix[ADDON_PICK_PREFIX_MAX + 1];
    uint8_t uuid[ADDON_PICK_UUIDS_MAX][16];
} addon_pick_decl_t;
