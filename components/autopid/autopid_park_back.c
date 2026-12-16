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
 *        a command that waited for its monitor to end, and the two small
 *        decisions around it. The chip must be home (`ATCAF1`, on the car's
 *        bus) before the waiting command is let in, whichever way the park
 *        ended; the steps are injected (ap_park_back_ops_t), the real ones
 *        are in autopid_park_poller.c.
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

void ap_park_back_run(const ap_park_back_ops_t *o, bool caf1_sent, bool home)
{
    bool away = o->away();

    if (away && (home || o->waiting()))
    {
        if (!caf1_sent && !o->lapsed())
        {
            o->caf1();
        }

        /* what is left of the restore stops when the keep ran out: a
           waiting claim has the chip, and these would land between its
           requests; the next normal pass sets the chip right instead */
        if (o->lapsed())
        {
            o->abandon();
            o->restored();
            return;
        }

        o->leave();
    }

    o->restored();
}
