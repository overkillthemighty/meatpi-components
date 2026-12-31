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
 * @file addon_list.c
 * @brief addon_manager_list(): the add-ons' state as GET /api/addons shows
 *        it, and the recovery-mode hold (moved out of addon_manager.c,
 *        2026-12-18, to keep that file under 700 lines).
 */
#include "addon_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"
#include "restart_tracker.h"

#include "addon_manager_private.h"
#include "addon_ble.h"
#include "addon_ble_conn.h"
#include "addon_uninstall.h"
#include "addon_restart.h"

static const char *TAG = "addon_manager";

size_t addon_manager_list(addon_info_t *out, size_t max)
{
    int64_t now = addon_now_ms();
    size_t n = 0;

    addon_lock();

    for (size_t i = 0; i < addon_slot_count() && n < max; i++, n++)
    {
        const addon_slot_t *s = addon_slot((uint8_t)i);
        addon_info_t *a = &out[n];

        memset(a, 0, sizeof(*a));
        memcpy(a->id, s->man.id, sizeof(a->id));
        memcpy(a->version, s->man.version, sizeof(a->version));
        snprintf(a->name, sizeof(a->name), "%s",
                 s->man.name[0] != '\0' ? s->man.name : s->man.id);
        memcpy(a->detail, s->detail, sizeof(a->detail));
        a->state = s->state;
        a->reason = s->reason;
        a->disabled_by = (s->state == ADDON_STATE_DISABLED)
                         ? (addon_off_by_t)s->off_by : ADDON_OFF_NONE;
        a->crashes_in_a_row = (a->disabled_by == ADDON_OFF_CRASHES) ? s->streak.n : 0;
        a->flag_saved = s->off_saved;
        a->psram_used = (uint32_t)s->mem.used;
        a->psram_peak = (uint32_t)s->mem.peak;
        a->psram_cap = (uint32_t)s->man.psram_kb * 1024;
        a->cpu = s->man.cpu;
        a->cpu_permille = addon_cpu_duty(&s->cpu, now);
        a->crashes = s->crashes.total;
        a->emits_dropped = s->emit_dropped;
        a->actions_dropped = s->hs.actions_dropped;
        a->perms = s->man.perms;
        /* 2026-12-30: what a replaced folder waits to start as */
        snprintf(a->installed_version_pending,
                 sizeof(a->installed_version_pending), "%s", s->replaced);
        a->ble_scans = addon_manifest_ble_scans(&s->man);
        a->audits_dropped = s->audits_dropped;
        a->serial_errors = s->serial_errors;
        a->logger_dropped = s->logger_dropped;
        addon_ble_info(addon_slot_index(s), &a->ble_scanning, &a->ble_reports,
                       &a->ble_dropped, &a->ble_errors);
        a->ble_conn = (uint8_t)addon_manifest_ble_conn(&s->man);
        addon_ble_conn_info(addon_slot_index(s), &a->ble_connected, &a->ble_connects,
                            &a->ble_connect_fails, &a->ble_notifies_dropped);
        /* 2026-12-29: the pure refusal check, the state read here */
        addon_restart_in_t in =
        {
            .state = s->state, .reason = s->reason, .off_by = s->off_by,
            .replaced = (s->replaced[0] != '\0'),
            .no_task = !addon_manager_has_task(),
            .sleep_pending = addon_manager_sleep_pending(),
        };

        a->restartable = (addon_restart_refusal(&in) == NULL);
        a->uptime_s = (s->state == ADDON_STATE_RUNNING)
                      ? (uint32_t)((now - s->started_ms) / 1000) : 0;
    }

    addon_unlock();
    return n;
}

/** Recovery mode (restart_tracker): every add-on stays registered, so the
 *  rules that name its actions and events still load, and none is started.
 *  Until a user clears it (POST /api/recovery/clear) and restarts. */
bool addon_held_in_recovery(void)
{
    const char *why = restart_tracker_recovery_check(ADDON_MANAGER_TASK_NAME);

    if (why == NULL)
    {
        return false;
    }

    size_t held = 0;

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (s->state == ADDON_STATE_LOADED)
        {
            addon_set_state(s, ADDON_STATE_SKIPPED, ADDON_REASON_RECOVERY,
                            "recovery mode: not started");
            held++;
        }
    }

    ESP_LOGW(TAG, "recovery mode: %u add-on(s) registered, none started (%s)",
             (unsigned)held, why);
    return true;
}
