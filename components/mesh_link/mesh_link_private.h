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

/** Internals shared across the mesh_link .c files. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#include "mesh_link_auth.h"

#define ML_RECENT_MAX 8

typedef struct
{
    bool          enabled;
    bool          reply_refusals;
    uint32_t      heartbeat_s;
    ml_auth_cfg_t auth;
} ml_config_t;

/* ---- settings (mesh_link_settings.c) ------------------------------------ */

esp_err_t ml_settings_register(void);
const ml_config_t *ml_settings_config(void);
bool ml_settings_is_configured(void);

/* ---- events (mesh_link_events.c) ---------------------------------------- */

void ml_events_register(void);
void ml_events_cmd(const char *from, const char *sender, const ml_cmd_t *cmd,
                   bool pki);
void ml_events_refused(const char *from, const char *sender, const char *cmd,
                       const char *reason);

/* ---- HTTP (mesh_link_http.c) -------------------------------------------- */

esp_err_t ml_http_register(void);

/* ---- the engine (mesh_link.c), for events and HTTP ---------------------- */

/** The status document of GET /api/mesh into @p o. */
void ml_status_json(cJSON *o);

/** "!hex" / decimal / allow-list name / "last" -> node. */
bool ml_resolve_to(const char *s, uint32_t *node);
