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
 * @file addon_ble_conn_private.h
 * @brief What addon_ble_conn.c (the link, the requests) shares with
 *        addon_ble_conn_run.c (the events and the lease on addon_run): the
 *        state of each add-on's link. addon_run's alone but for the event
 *        queue, which the host task fills under ble_mux.
 */
#pragma once

#include "addon_ble_conn.h"
#include "addon_ble_private.h"

typedef enum
{
    PH_IDLE = 0,
    PH_CONNECTING,
    PH_UP,
    PH_ENDING,              /* ble_manager was asked to end it: DOWN follows */
} phase_t;

typedef struct
{
    addon_cq_t    q;        /* the host task puts, addon_run takes (ble_mux) */
    addon_cops_t  ops;      /* addon_run's */
    addon_csubs_t subs;
    bool          overflow; /* the host task: an event did not fit            */
    addon_disc_buf_t *disc; /* 2026-12-31: PSRAM, made by the first ble.services (set
                               under ble_mux), freed with the connection        */
} conn_t;


extern conn_t *cn_conn[ADDON_MAX];          /* allocated at the first connect, freed at stop */
extern uint8_t cn_phase[ADDON_MAX];         /* phase_t                       */
extern uint8_t cn_link[ADDON_MAX];          /* ble_manager's link number     */
extern uint8_t cn_end[ADDON_MAX];           /* addon_conn_end_t              */
extern uint16_t cn_mtu[ADDON_MAX];
extern int64_t cn_up_ms[ADDON_MAX];
extern uint32_t cn_connects[ADDON_MAX];
extern uint32_t cn_fails[ADDON_MAX];
extern uint32_t cn_ndrop[ADDON_MAX];

/** 2026-12-31: a characteristic is no longer subscribed: its entry and its gap mark go,
 *  under ble_mux (the host task reads both there). */
void cn_subs_drop(conn_t *c, const uint8_t svc[16], const uint8_t chr[16]);
/** The link ended: every subscription and every gap mark goes, under ble_mux. */
void cn_subs_clear(conn_t *c);

/** "addon:<id>", ble_manager's owner name. */
void cn_owner_of(const addon_slot_t *s, char *out, size_t n);
