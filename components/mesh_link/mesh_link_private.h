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
#include "mesh_link_pb.h"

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

typedef enum
{
    ST_OFF = 0,
    ST_WAIT_PORT,
    ST_HANDSHAKE,
    ST_READY,
} ml_state_t;

typedef struct
{
    int64_t  at_us;
    uint32_t from;
    uint32_t id;
    bool     pki;
    uint8_t  key[32];
    uint8_t  key_len;
    char     cmd[ML_WORD_MAX];
    uint8_t  verdict;
} ml_recent_t;

typedef struct
{
    uint32_t frames;
    uint32_t decode_errors;
    uint32_t packets;
    uint32_t dms;
    uint32_t accepted;
    uint32_t refused;
    uint32_t strangers;
    uint32_t unproven;
    uint32_t sent;
    uint32_t send_errors;
    uint32_t handshakes;
    uint32_t heartbeats;
    uint32_t sessions_lost;      /* the node fell back to its text log      */
} ml_stats_t;

typedef struct
{
    uint8_t     state;           /* ml_state_t                             */
    uint32_t    node;
    int64_t     boot_epoch;
    bool        synced;
    uint32_t    desyncs;
    uint32_t    discarded;
    uint32_t    rxq_full;
    uint32_t    voided;
    uint32_t    held_full;
    ml_stats_t  stats;
    int64_t     now_us;
    uint8_t     n_recent;
    ml_recent_t recent[ML_RECENT_MAX];   /* newest first */
} ml_snapshot_t;

/** Copy everything GET /api/mesh shows (mesh_link.c). */
void ml_snapshot(ml_snapshot_t *out);

/** The status document of GET /api/mesh into @p o (mesh_link_status.c). */
void ml_status_json(cJSON *o);

/** "!hex" / decimal / allow-list name / "last" -> node. */
bool ml_resolve_to(const char *s, uint32_t *node);
