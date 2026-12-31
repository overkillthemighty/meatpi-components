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
 * @file addon_crash.c
 * @brief What the engine does when an add-on's VM stops with an error
 *        (moved out of addon_manager.c, 2026-12-24, to keep that file under
 *        700 lines, with the disable after repeated crashes).
 *
 * Two limits meet here (2026-12-24):
 *  - `auto_disable_crashes` (2026-12-24): that many crashes in a row (a gap
 *    of 10 minutes without one starts the count again) disable it for good,
 *    with a flag file, until a user enables it;
 *  - the old limit: the third crash within 10 minutes stops it until the
 *    next boot (state disabled, `disabled_by` restart, nothing written).
 *    It applies only when `auto_disable_crashes` is 0: with a limit above 0
 *    the lasting disable replaces it, so every limit from 1 to 20 is reached
 *    (a crash loop still ends: at the limit it is disabled).
 * Neither touches the other add-ons. Recovery mode (restart_tracker) is a
 * different thing: it holds every add-on after the device itself restarted
 * too often, and while it holds nothing runs, so nothing crashes and
 * nothing is counted.
 */
#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#include "addon_manager_private.h"
#include "addon_ble.h"
#include "addon_uninstall.h"
#include "addon_disable.h"
#include "addon_publish.h"

static const char *TAG = "addon_manager";

/** The engine stops @p s for @p why: its statuses go false and its values
 *  missing, its VM goes, then it starts again in 10 s, or stays off: until
 *  the next boot (the old limit, only with `auto_disable_crashes` 0) or for
 *  good (its `auto_disable_crashes`-th crash in a row). */
void addon_crash(addon_slot_t *s, addon_reason_t why)
{
    addon_reg_stopped(s);
    addon_serial_stopped(s);            /* before its VM: its buffer */
    addon_ble_stopped(s);               /* ... and its Bluetooth scan */
    addon_pub_release(s);               /* 2026-12-29: its values go now */

    size_t left = addon_vm_stop(s);
    int64_t now = addon_now_ms();

    addon_kv_close(s);                  /* its store written if it changed */

    if (left > 0)
    {
        ESP_LOGW(TAG, "%s: its VM left %u bytes behind", s->man.id,
                 (unsigned)left);
    }

    char why_text[ADDON_DETAIL_LEN];

    snprintf(why_text, sizeof(why_text), "%s", s->detail);

    if (addon_park_replaced(s))
    {
        /* 2026-12-29: its folder was replaced by an upgrade: stopped until a
           restart, no crash counted, no flag written */
        ESP_LOGW(TAG, "%s stopped (%s: %s): not started again on the new "
                 "files", s->man.id, addon_reason_name(why), why_text);
        addon_publish_stopped(s);
        return;
    }

    /* 2026-12-30: a start refused for want of free PSRAM (the add-on's code
       never ran) is tried again in 10 s but is no crash in a row: nothing
       is counted, so it can never be disabled for good by a short moment
       of low memory. The reason and detail stay for the UI. */
    addon_crash_verdict_t v = addon_reason_is_crash(why)
        ? addon_crash_judge(&s->crashes, &s->streak, now, addon_auto_limit())
        : ADDON_CRASH_RESTART;

    s->restart_ms = (v == ADDON_CRASH_RESTART) ? now + ADDON_RESTART_DELAY_MS
                                               : 0;

    if (v == ADDON_CRASH_DISABLE)
    {
        /* the flag first, then the state: an enable that sees the state
           disabled finds the flag there, and one that comes before it is
           refused (off_by is set, the add-on still runs) */
        addon_lock();
        s->off_by = ADDON_OFF_CRASHES;
        s->reason = why;
        addon_unlock();
        addon_auto_disable(s);
    }
    else if (v == ADDON_CRASH_STOP_UNTIL_BOOT)
    {
        addon_lock();
        s->off_by = ADDON_OFF_RESTART;
        s->off_saved = false;
        addon_unlock();
    }

    addon_set_state(s, (v == ADDON_CRASH_RESTART) ? ADDON_STATE_CRASHED
                                                  : ADDON_STATE_DISABLED,
                    why, s->detail);
    ESP_LOGW(TAG, "%s stopped (%s: %s)%s", s->man.id, addon_reason_name(why),
             s->detail,
             (v == ADDON_CRASH_DISABLE)
             ? ": disabled until a user enables it, its crashes in a row "
               "reached auto_disable_crashes"
             : (v == ADDON_CRASH_STOP_UNTIL_BOOT)
             ? ": off until the next boot, its third crash in 10 minutes"
             : ": it starts again in 10 s");
    addon_publish_stopped(s);
}
