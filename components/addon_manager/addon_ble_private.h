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
 * @file addon_ble_private.h
 * @brief What addon_ble.c (the scan) shares with addon_ble_run.c (the
 *        deliveries): a subscription and the state of the shared scan.
 *        Both run on addon_run's task, but for the host task's side.
 */
#pragma once

#include "freertos/FreeRTOS.h"

#include "addon_ble.h"

typedef struct
{
    addon_bq_t         q;           /* the host task puts, addon_run takes  */
    addon_ble_filter_t f;
    addon_ble_sp_t     sp;          /* its request, defaults filled in      */
    addon_brate_t      rate;        /* addon_run's                          */
    addon_seen_t       seen;        /* the host task's: software duplicates */
    uint32_t           busy;        /* host-task passes holding it          */
    uint8_t            max_rate;
    uint8_t            slot;
} scan_t;

/* the subscriptions by slot: addon_run writes under ble_mux, the host task
   reads under it */
extern scan_t *ble_sub[ADDON_MAX];
extern portMUX_TYPE ble_mux;

extern bool ble_posted;                 /* a wake waits                    */
extern bool ble_recon;                  /* look at the scan again          */
extern uint32_t ble_dirty;              /* slots owed an on_state          */
extern bool ble_has_state[ADDON_MAX];
extern int64_t ble_state_ms[ADDON_MAX];
extern uint32_t ble_reports[ADDON_MAX];
extern uint32_t ble_errors[ADDON_MAX];

/** A scan that Bluetooth ended behind the add-ons' back ends them. */
void addon_ble_reconcile(void);

/** An exception of an add-on's ble callback @p key (@p r the pcall's result):
 *  counted and logged, the add-on goes on; its time and memory limits are thrown on. */
void addon_ble_soft(struct bvm *vm, addon_slot_t *s, int r, const char *key);
