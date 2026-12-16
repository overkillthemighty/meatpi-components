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
 * @file autopid_park_poller.c
 * @brief The poller task's two steps of the park (autopid_park.h): each
 *        loop's decision and the idle wait, parked or not. Out of
 *        autopid_poller.c 2026-12-02 (700-line rule, after beta.17's
 *        keep-awake lease); behaviour unchanged. The turn's end of a pass
 *        too since 2026-12-11 (the poller's turn_off(), which keeps it
 *        while parked).
 */
#include "autopid_park.h"

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dev_status_manager.h"

#include "autopid_bus.h"
#include "autopid_poller.h"
#include "autopid_private.h"
#include "autopid_runner_private.h"
#include "autopid_transport.h"

bool ap_park_step(ap_park_in_t *in, bool was_parked, bool base_owed,
                  void (*base_back)(bool now), bool *bus_out)
{
    if (!ap_park_on() && !was_parked)
    {
        return false;
    }

    if (!was_parked && *bus_out)
    {
        /* a row left the chip on another bus: the poller takes it home in
           this pass (after this step), and the park starts in the next. A
           park started now would have that way home sent into its monitor
           (2026-12-11, seen in review: the pause beginning right behind a
           row on another bus, or the last group of the chip switched off) */
        return false;
    }

    in->enabled = ap_core_enabled();
    in->pause_all = ap_settings_pause_all();
    in->sleeping = (dev_status_manager_get() & DEV_STATUS_BIT_SLEEP) != 0;
    in->waiters = ap_park_command_waits();
    in->held = ap_be()->command_held != NULL && ap_be()->command_held();

    if (!was_parked && base_owed && (in->paused_voltage || in->quiet) &&
        in->enabled && !in->client && !in->busy && !in->sleeping &&
        !in->waiters && !in->held)
    {
        base_back(true); /* an app's ATS0 etc.: the baseline first */
    }

    bool parked = ap_park_update(in);

    if (was_parked && !parked)
    {
        /* left on that bus (not after a hand-over): home as after a row */
        *bus_out = (ap_bus_now() != AP_BUS_OBD);
    }
    else if (!parked && ap_park_left_bus())
    {
        *bus_out = true; /* a start that failed half way (2026-12-02) */
    }

    return parked;
}

static bool back_away(void)
{
    return ap_bus_now() != AP_BUS_OBD;
}

static void back_caf1(void)
{
    char resp[64];

    (void)ap_base_request_tr("ATCAF1", resp, sizeof(resp), AP_PARK_SETUP,
                             NULL);
}

static void back_leave(void)
{
    ap_bus_leave(NULL);
}

static void back_restored(void)
{
    if (ap_be()->txn_end != NULL)
    {
        ap_be()->txn_end(); /* the restore's hold ends: a command may go */
    }
}

void ap_park_chip_back(bool caf1_sent, bool home, bool client)
{
    static const ap_park_back_ops_t ops =
    {
        .away = back_away,
        .waiting = ap_park_command_waits,
        .caf1 = back_caf1,
        .leave = back_leave,
        .restored = back_restored,
    };

    ap_park_back_run(&ops, caf1_sent, home, client);
}

bool ap_park_monitor_end(void)
{
    if (ap_be()->monitor_to_txn != NULL && ap_be()->monitor_to_txn() == ESP_OK)
    {
        return true;
    }

    ap_be()->release(); /* a monitor that is not the park's: as it was */
    return false;
}

void ap_park_home_for_waiter(void)
{
    /* the chip is on another bus (a row, a window) and a task waits for it:
       home first, as one hold, so what is let through finds it there */
    if (!ap_park_active() && ap_bus_now() != AP_BUS_OBD &&
        ap_be()->txn_begin != NULL &&
        ap_be()->txn_begin(AP_PARK_CLAIM) == ESP_OK)
    {
        ap_bus_leave(NULL);
        ap_be()->txn_end();
    }
}

void ap_park_pass_over(bool parked, bool *turn)
{
    if (!parked && *turn)
    {
        ap_be()->turn_end(); /* an app never waits for an idle poller */
        *turn = false;
    }
}

void ap_park_idle(bool parked, uint32_t ticks, ap_param_t *scratch,
                  bool *turn)
{
    if (!parked)
    {
        dev_status_manager_set(DEV_STATUS_BIT_AUTOPID_IDLE);
        ap_park_pass_over(false, turn);

        ulTaskNotifyTake(pdTRUE, ticks);
        return;
    }

    dev_status_manager_clear(DEV_STATUS_BIT_AUTOPID_IDLE);

    if (!*turn && ap_be()->turn_begin != NULL)
    {
        *turn = ap_be()->turn_begin(AP_CLIENT_YIELD_MS);
    }

    if (!ap_park_listen(ticks, scratch, *turn) && !ap_park_active())
    {
        /* handed over to an app (park_hand_over): the chip is home, and the
           turn goes back now, so its waiting command reaches the prompt
           before the poller's next pass could open a window (2026-12-11,
           review: the turn was kept for the rest of that pass) */
        ap_park_pass_over(false, turn);
    }
}
