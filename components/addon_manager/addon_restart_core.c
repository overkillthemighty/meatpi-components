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
 * @file addon_restart_core.c
 * @brief Pure (2026-12-29): may one add-on be restarted, or the sentence
 *        that refuses it. Host-tested.
 */
#include "addon_restart.h"
#include "addon_disable.h"

#include <stdio.h>

const char *addon_restart_refusal(const addon_restart_in_t *in)
{
    if (in->state == ADDON_STATE_REMOVED)
    {
        return ADDON_ERR_REMOVED;
    }

    /* off by the user, by crashes, or until the next boot; off_by is set
       before the state of an engine's disable is published */
    if (in->state == ADDON_STATE_DISABLED || in->off_by != ADDON_OFF_NONE)
    {
        return ADDON_ERR_RESTART_OFF;
    }

    /* loaded and never started, refused at start or by its manifest,
       skipped by recovery mode, enabled and waiting for the restart, or
       no task at all: nothing of it ran since boot */
    if (in->no_task || (in->state != ADDON_STATE_RUNNING &&
                        in->state != ADDON_STATE_CRASHED &&
                        in->state != ADDON_STATE_STOPPED))
    {
        return ADDON_ERR_RESTART_NOT_STARTED;
    }

    /* a stop for sleep that waits is as good as done: nothing is started */
    if (in->sleep_pending ||
        (in->state == ADDON_STATE_STOPPED && in->reason == ADDON_REASON_SLEEP))
    {
        return ADDON_ERR_RESTART_SLEEP;
    }

    if (in->replaced)
    {
        return ADDON_ERR_RESTART_REPLACED;
    }

    return NULL;
}

size_t addon_restart_failed_text(char *buf, size_t cap, addon_state_t st,
                                 const char *detail)
{
    int w = snprintf(buf, cap, "the add-on was stopped but did not start "
                     "again (%s): restart the WiCAN to start it",
                     (detail != NULL && detail[0] != '\0')
                     ? detail : addon_state_name(st));

    if (w < 0 || cap == 0)
    {
        return 0;
    }

    return ((size_t)w < cap) ? (size_t)w : cap - 1;
}
