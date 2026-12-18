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
 * @file addon_events.c
 * @brief The `addon.stopped {id, reason}` event: its source declaration
 *        and its publication (moved out of addon_manager.c, 2026-12-18, to
 *        keep that file under 700 lines).
 */
#include <stdio.h>
#include <string.h>

#include "event_manager.h"

#include "addon_manager_private.h"
#include "addon_uninstall.h"

void addon_declare_stopped_source(void)
{
    static const em_key_decl_t KEYS[] =
    {
        { "id", EM_VAL_STR },
        { "reason", EM_VAL_STR },
    };
    static const em_source_decl_t STOPPED =
    {
        .source = "addon", .name = "stopped",
        .description = "an add-on was stopped by the engine (its reason: "
                       "exception, timeout, cpu, oom)",
        .keys = KEYS, .n_keys = 2,
    };

    (void)event_manager_declare_source(&STOPPED);
}

void addon_publish_stopped(const addon_slot_t *s)
{
    em_event_t ev;

    memset(&ev, 0, sizeof(ev));
    snprintf(ev.source, sizeof(ev.source), "addon");
    snprintf(ev.name, sizeof(ev.name), "stopped");
    ev.kv[ev.n++] = em_kv_str("id", s->man.id);
    ev.kv[ev.n++] = em_kv_str("reason", addon_reason_name(s->reason));
    (void)event_manager_publish(&ev);
}
