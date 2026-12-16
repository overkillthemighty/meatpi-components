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
 * @file autopid_park_back.c
 * @brief PURE (host-tested, 2026-12-15): how the park gives the chip back to
 *        a command that waited for its monitor to end, the order of a
 *        session's start, and two small decisions around them. The chip
 *        must be home (`ATCAF1`, on the car's bus) before the waiting command
 *        is let in, except behind an app's byte; the steps are injected
 *        (ap_park_back_ops_t, ap_park_open_ops_t), the real ones are in
 *        autopid_park.c and autopid_park_poller.c.
 */
#include "autopid_park.h"

#include "autopid_transport.h"

bool ap_park_command_waits(void)
{
    return ap_be()->waiters != NULL && ap_be()->waiters() > 0;
}

bool ap_window_ends_for_command(bool poller_window)
{
    /* a filter window of the poller's own ends early for a waiting command;
       a test's window is the user's own call (2026-12-15) */
    return poller_window && ap_park_command_waits();
}

void ap_park_back_run(const ap_park_back_ops_t *o, bool caf1_sent, bool home,
                      bool client)
{
    /* an app's byte went out: nothing of ours may follow it, not even the
       way home; the restore's hold ends and that is all */
    if (!client && o->away() && (home || o->waiting()))
    {
        if (!caf1_sent)
        {
            o->caf1();
        }

        o->leave();
    }

    o->restored();
}

bool ap_park_open_run(const ap_park_open_ops_t *o, bool yields)
{
    if (o->txn_begin() != ESP_OK)
    {
        return false; /* nothing was changed on the chip */
    }

    /* the hold is still ours on a failure before the monitor: failed()
       ends it with the restore */
    if (!o->setup() || o->to_monitor(yields) != ESP_OK)
    {
        o->failed();
        return false;
    }

    if (o->subscribe() != ESP_OK)
    {
        o->monitor_end();
        o->failed();
        return false;
    }

    if (o->atma() != ESP_OK)
    {
        o->unsubscribe();
        o->monitor_end();
        o->failed();
        return false;
    }

    return true;
}
