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
 * @file mesh_link_nodecfg.h
 * @brief What the node's own configuration says, and which settings are a
 *        problem for a command link (pure, host-tested, 2026-12-10).
 *
 * The want_config handshake sends the node's Config and ModuleConfig, one
 * variant per section, and its DeviceMetadata (firmware version).
 * ml_nodecfg_feed() reads those out of FromRadio frames: config (5), module
 * config (9), metadata (13); everything else, in or out of them, is skipped
 * by tag. proto3 leaves a false / 0 field out, so a section that was never
 * received is never warned about (the `seen` mask), while an absent field
 * inside a received section is false / 0.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ML_NC_FW_MAX 24            /* firmware_version kept, characters  */

/* sections received (ml_nodecfg_t.seen) */
#define ML_NC_DEVICE    0x01u
#define ML_NC_POWER     0x02u
#define ML_NC_NETWORK   0x04u
#define ML_NC_BLUETOOTH 0x08u
#define ML_NC_SECURITY  0x10u
#define ML_NC_MQTT      0x20u
#define ML_NC_SF        0x40u
#define ML_NC_META      0x80u

/* Config.DeviceConfig.Role / RebroadcastMode / BluetoothConfig.PairingMode */
#define ML_ROLE_CLIENT_MUTE 1
#define ML_REBROADCAST_NONE 4
#define ML_BT_NO_PIN        2

typedef struct
{
    char    fw[ML_NC_FW_MAX + 1];
    uint8_t seen;                  /* ML_NC_* sections received          */
    uint8_t role;
    uint8_t rebroadcast_mode;
    uint8_t bt_mode;
    uint8_t n_admin_keys;
    bool    is_power_saving;
    bool    wifi_enabled;
    bool    bt_enabled;
    bool    admin_channel_enabled;
    bool    mqtt_enabled;
    bool    sf_enabled;
    bool    sf_server;
} ml_nodecfg_t;

void ml_nodecfg_init(ml_nodecfg_t *c);

/** Merge one FromRadio frame body into @p c. A variant is committed only
 *  when it parsed completely. false = a malformed frame (nothing from the
 *  bad variant is kept); a frame with no config in it is true, unchanged. */
bool ml_nodecfg_feed(ml_nodecfg_t *c, const uint8_t *buf, size_t len);

/* warning bits, in the order of ml_nodecfg_word() */
#define ML_NW_BLUETOOTH_ON    0x001u
#define ML_NW_BLUETOOTH_NOPIN 0x002u
#define ML_NW_SF_SERVER       0x004u
#define ML_NW_ADMIN_CHANNEL   0x008u
#define ML_NW_MQTT_ON         0x010u
#define ML_NW_WIFI_ON         0x020u
#define ML_NW_POWER_SAVING    0x040u
#define ML_NW_NO_REBROADCAST  0x080u
#define ML_NW_COUNT           8

uint16_t ml_nodecfg_warnings(const ml_nodecfg_t *c);

/** The word of warning bit @p n (0..ML_NW_COUNT-1), NULL beyond. */
const char *ml_nodecfg_word(unsigned n);

/** The words of @p mask, comma-separated, into @p buf (always terminated).
 *  Returns how many words the mask holds. */
unsigned ml_nodecfg_list(uint16_t mask, char *buf, size_t cap);
