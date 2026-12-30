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
 * @file addon_restart.h
 * @brief Internal (2026-12-29): restart ONE add-on, so that its settings
 *        apply without restarting the whole device.
 *
 * Coding Standard 4.2 stays: settings_manager never applies at runtime. An
 * add-on's own start is that add-on's boot: the restart stops its VM,
 * reads its section `addon_<id>` again and starts it again.
 *
 * The pure half (addon_restart_core.c) is host-tested: may a restart be
 * done, or which sentence refuses it. The glue is addon_restart.c: the
 * addon_run side and POST /api/addons/<id>/restart.
 */
#pragma once

#include "addon_manager_private.h"
#include "addon_disable.h"

struct httpd_req;

/* the sentences of the 409 refusals, word for word (ADDON_ERR_REMOVED and
   ADDON_ERR_BUSY are in addon_disable.h) */
#define ADDON_ERR_RESTART_OFF \
    "the add-on is turned off: turn it on with Enable on the Add-ons page, " \
    "then restart the WiCAN"
#define ADDON_ERR_RESTART_REPLACED \
    "the add-on was updated: restart the WiCAN to start the new version"
#define ADDON_ERR_RESTART_NOT_STARTED \
    "the add-on was not started at boot: restart the WiCAN"
#define ADDON_ERR_RESTART_SLEEP \
    "the add-ons are stopped because the WiCAN is going to sleep: try again " \
    "after it wakes up"
/* the 500 sentences */
#define ADDON_ERR_RESTART_TIMEOUT \
    "the add-on did not restart in time: try again"
#define ADDON_ERR_RESTART_NOT_QUEUED \
    "the add-on could not be asked to restart: try again"

/** What a restart looks at (copied under addon_lock). */
typedef struct
{
    addon_state_t  state;
    addon_reason_t reason;
    uint8_t        off_by;      /* addon_off_by_t: off, or going off  */
    bool           replaced;    /* an upgrade replaced its folder            */
    bool           no_task;     /* no addon_run task (nothing ran at boot)   */
    bool           sleep_pending; /* a stop for sleep waits (not done yet)   */
} addon_restart_in_t;

/** NULL: the add-on may restart (running, crashed, or stopped but not for
 *  sleep and not on a replaced folder); else the refusal's sentence. */
const char *addon_restart_refusal(const addon_restart_in_t *in);

/** addon_restart_in_t of @p s now (under addon_lock). */
void addon_restart_input(const addon_slot_t *s, addon_restart_in_t *in);

/** The addon_run side (addon_manager.c's inbox): the check again, then
 *  stop, settings read again, start. Sets what addon_restart_refused() and
 *  addon_restart_failed() return. */
void addon_restart_one(addon_slot_t *s);

/** The sentence with which the last addon_restart_one() refused, NULL when
 *  it restarted (read by the handler after addon_manager_restart(), whose
 *  busy flag keeps one restart at a time). */
const char *addon_restart_refused(void);

/** The engine restarts add-on @p slot (addon_manager.c): same handshake and
 *  waits as addon_manager_remove(). ESP_ERR_INVALID_STATE: no addon_run
 *  task, or another uninstall, disable or restart is under way. */
esp_err_t addon_manager_restart(uint8_t slot);

/** The addon_run task exists (addon_manager.c). */
bool addon_manager_has_task(void);

/** A stop for sleep was asked and is not done yet (addon_manager.c). */
bool addon_manager_sleep_pending(void);

/** The 500 sentence when the add-on was stopped but is not running again:
 *  `the add-on was stopped but did not start again (<detail>): restart the
 *  WiCAN to start it` (the state's
 *  word when @p detail is empty), cut to fit @p cap. @return its length. */
size_t addon_restart_failed_text(char *buf, size_t cap, addon_state_t st,
                                 const char *detail);

/** The 500 sentence of the last restart that stopped the add-on and did not
 *  start it, "" when it started (see addon_restart_refused()). */
const char *addon_restart_failed(void);

/** The stop and the start the restart is made of (addon_manager.c). */
void addon_stop_one(addon_slot_t *s, addon_reason_t why);
void addon_start_unless_replaced(addon_slot_t *s);

/** addon_settings.c: add-on @p slot's section `addon_<id>` read again from
 *  settings_manager into the slot (addon_run, its VM stopped). On a read
 *  that fails the values it had stay and one W line says so. */
esp_err_t addon_settings_reload(uint8_t slot);

/** POST /api/addons/<id>/restart, @p id already checked (addon_disable.c
 *  routes it, with the sign-in the other POSTs have). */
esp_err_t addon_restart_handler(struct httpd_req *req, const char *id);
