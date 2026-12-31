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
 * @file addon_ble_disc.h
 * @brief What a Bluetooth device offers, for `ble.services` (2026-12-31): the
 *        pure rules (addon_ble_disc_core.c, host-tested) that turn the entries
 *        ble_manager's discovery found into what the add-on is shown, the
 *        per-connection buffer the host task fills, and the Berry list
 *        (addon_bind_ble_disc.c).
 *
 * ble_manager hands over a flat array: a service entry, then its
 * characteristics, then the next service. The add-on is shown a list of
 * services, each with its characteristics, each with the words of its GATT
 * properties and the UUID in the text ble.read, ble.write and ble.subscribe
 * accept. Nothing here names a device: no address, no name.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "addon_ble.h"

#define ADDON_DISC_MAX      128     /* entries one discovery keeps (ble_manager's cap) */

#define ADDON_DISC_SVC      0
#define ADDON_DISC_CHR      1

/** One entry, a copy of ble_manager's, field by field. */
typedef struct
{
    uint8_t  kind;                  /* ADDON_DISC_SVC or ADDON_DISC_CHR          */
    uint8_t  props;                 /* GATT properties; 0 for a service          */
    uint8_t  uuid[16];              /* air order, as addon_uuid_t                */
    uint16_t handle;                /* service: start handle; characteristic: value handle */
} addon_disc_entry_t;

/** The buffer of one connection (PSRAM, made at the first ble.services, freed
 *  with the connection): what the host task copied in. Valid from the
 *  DISCOVERED event until the callback has built its list. */
typedef struct
{
    addon_disc_entry_t e[ADDON_DISC_MAX];
} addon_disc_buf_t;

/** "broadcast", "read", "write_no_response", "write", "notify", "indicate",
 *  "signed_write", "extended": the words of the bits set in @p props, in the
 *  order of the bits from 0x01 up, into @p out. @return how many (0..8). */
size_t addon_disc_props_words(uint8_t props, const char *out[8]);

/** A service and its characteristics, a window into the entry array. */
typedef struct
{
    const addon_disc_entry_t *svc;
    const addon_disc_entry_t *chr;      /* the first; NULL when @p nchr is 0         */
    size_t                    nchr;
} addon_disc_group_t;

/** The next service of @p e (@p n entries) from @p *pos, with the entries up
 *  to the next service as its characteristics; @p *pos moves past them. An
 *  entry that is not a service before the first service is skipped. false: no
 *  more services. Start with @p *pos 0. */
bool addon_disc_next(const addon_disc_entry_t *e, size_t n, size_t *pos,
                     addon_disc_group_t *out);

/** The Berry list of the entries (addon_bind_ble_disc.c): a list of maps
 *  {uuid, handle, chars: [{uuid, handle, props: [words]}]}, left on the stack. */
void addon_bind_ble_disc_push(struct bvm *vm, const addon_disc_entry_t *e, size_t n);
