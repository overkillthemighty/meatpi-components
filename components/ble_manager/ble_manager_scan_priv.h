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
 * @file ble_manager_scan_priv.h
 * @brief The scan arbiter's state, shared by ble_manager_scan.c (start, stop,
 *        the controller's reports) and ble_manager_scan_restart.c (the
 *        restart of a scan that ended under its owner, the pause for a
 *        connect). Split in 2026-12-30 when the arbiter's file reached the
 *        size limit; no statement of the arbiter changed in the move but
 *        the names of the shared state (g_sc.<field>).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_timer.h"

#include "host/ble_hs.h"

#include "ble_manager.h"

typedef struct
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    ble_manager_adv_cb_t cb;        /* NULL: reports are dropped                */
    uint32_t word;                  /* blm_scan_word_*: generation, on          */
    int in_cb;                      /* in a callback or a restart (a count)     */
    struct ble_gap_disc_params dp;  /* what a restart starts again with         */
    esp_timer_handle_t rs_timer;    /* a restart, off the host's callback       */
    uint32_t rs_gen;                /* the generation the restart is for        */
    uint32_t started_ms;            /* when the scan last (re)started           */
    uint32_t restarts;              /* since boot, for the log line             */
    bool rs_after_sync;             /* a restart waits for the host's sync      */
    bool paused;                    /* a connect is being made (2026-12-30)     */
} blm_sc_t;

extern blm_sc_t g_sc;

/* ble_manager_scan.c */
void blm_scan_lock(void);               /* start and stop: never the host task  */
void blm_scan_unlock(void);
void blm_scan_ended(uint32_t gen);      /* the controller ended scan @p gen     */
bool blm_scan_log_kind(int kind);       /* 0 host ended it, 1 reset, 2 restarted */
uint32_t blm_scan_now_ms(void);
int blm_scan_disc_event(struct ble_gap_event *event, void *arg);

/* ble_manager_scan_restart.c */
void blm_scan_restart_cb(void *arg);    /* the esp_timer task                   */
void blm_scan_pause_for_reset(uint32_t gen);    /* a host reset under scan @p gen */
