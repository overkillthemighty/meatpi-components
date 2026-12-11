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
 * @file mesh_link_status.c
 * @brief The GET /api/mesh document, from an engine snapshot.
 */
#include <stdio.h>
#include <stdlib.h>

#include "esp_heap_caps.h"

#include "rtc_manager.h"

#include "mesh_link_private.h"

static const char *state_word(uint8_t s)
{
    switch (s)
    {
        case ST_WAIT_PORT: return "wait_port";
        case ST_HANDSHAKE: return "handshake";
        case ST_READY:     return "ready";
        default:           return "off";
    }
}

static void add_stats(cJSON *o, const ml_snapshot_t *sn)
{
    cJSON *st = cJSON_AddObjectToObject(o, "stats");

    cJSON_AddNumberToObject(st, "frames", sn->stats.frames);
    cJSON_AddNumberToObject(st, "decode_errors", sn->stats.decode_errors);
    cJSON_AddBoolToObject(st, "synced", sn->synced);
    cJSON_AddNumberToObject(st, "desyncs", sn->desyncs);
    cJSON_AddNumberToObject(st, "discarded_bytes", sn->discarded);
    cJSON_AddNumberToObject(st, "rxq_full", sn->rxq_full);
    cJSON_AddNumberToObject(st, "held_voided", sn->voided);
    cJSON_AddNumberToObject(st, "held_full", sn->held_full);
    cJSON_AddNumberToObject(st, "packets", sn->stats.packets);
    cJSON_AddNumberToObject(st, "dms", sn->stats.dms);
    cJSON_AddNumberToObject(st, "accepted", sn->stats.accepted);
    cJSON_AddNumberToObject(st, "refused", sn->stats.refused);
    cJSON_AddNumberToObject(st, "strangers", sn->stats.strangers);
    cJSON_AddNumberToObject(st, "unproven", sn->stats.unproven);
    cJSON_AddNumberToObject(st, "challenges", sn->stats.challenges);
    cJSON_AddNumberToObject(st, "challenges_limited", sn->stats.challenges_limited);
    cJSON_AddNumberToObject(st, "challenges_locked", sn->stats.challenges_locked);
    cJSON_AddNumberToObject(st, "sent", sn->stats.sent);
    cJSON_AddNumberToObject(st, "send_errors", sn->stats.send_errors);
    cJSON_AddNumberToObject(st, "handshakes", sn->stats.handshakes);
    cJSON_AddNumberToObject(st, "heartbeats", sn->stats.heartbeats);
    cJSON_AddNumberToObject(st, "sessions_lost", sn->stats.sessions_lost);
    cJSON_AddNumberToObject(st, "reports", sn->stats.reports);
    cJSON_AddNumberToObject(st, "report_errors", sn->stats.report_errors);
    cJSON_AddNumberToObject(st, "last_report_bytes", sn->stats.last_report_len);
    cJSON_AddNumberToObject(st, "reports_delivered", sn->stats.reports_delivered);
    cJSON_AddNumberToObject(st, "reports_failed", sn->stats.reports_failed);
    cJSON_AddNumberToObject(st, "report_retries", sn->stats.report_retries);
    cJSON_AddNumberToObject(st, "reports_skipped", sn->stats.reports_skipped);
    cJSON_AddNumberToObject(st, "pki_refused", sn->stats.pki_refused);
}

/* the node's firmware and the configuration warnings of its last handshake */
static void add_node(cJSON *o)
{
    ml_nodecfg_t nc;
    uint16_t warn = 0;

    ml_node_info(&nc, &warn);
    cJSON_AddStringToObject(o, "node_fw", nc.fw);

    cJSON *arr = cJSON_AddArrayToObject(o, "node_warnings");

    for (unsigned i = 0; i < ML_NW_COUNT; i++)
    {
        if (warn & (1u << i))
        {
            cJSON_AddItemToArray(arr, cJSON_CreateString(ml_nodecfg_word(i)));
        }
    }
}

void ml_status_json(cJSON *o)
{
    const ml_config_t *cfg = ml_settings_config();
    ml_snapshot_t *sn = heap_caps_malloc(sizeof(*sn), MALLOC_CAP_SPIRAM);
    char n[12];
    char hex[65];

    if (sn == NULL)
    {
        cJSON_AddStringToObject(o, "error", "no memory");
        return;
    }
    ml_snapshot(sn);

    cJSON_AddBoolToObject(o, "enabled", cfg->enabled);
    cJSON_AddStringToObject(o, "state", state_word(sn->state));
    ml_node_str(sn->node, n, sizeof(n));
    cJSON_AddStringToObject(o, "node", sn->node ? n : "");
    cJSON_AddBoolToObject(o, "clock_valid", rtc_manager_time_valid());
    cJSON_AddNumberToObject(o, "boot_epoch", (double)sn->boot_epoch);
    cJSON_AddNumberToObject(o, "allowed", cfg->auth.n_allow);
    add_stats(o, sn);
    add_node(o);

    /* the last DMs to our node, newest first; the full sender key so it
     * can be pinned in `allow` (public keys are not secret) */
    cJSON *rec = cJSON_AddArrayToObject(o, "recent");

    for (int k = 0; k < sn->n_recent; k++)
    {
        const ml_recent_t *r = &sn->recent[k];
        cJSON *e = cJSON_CreateObject();

        ml_node_str(r->from, n, sizeof(n));
        cJSON_AddNumberToObject(e, "age_s",
                                (double)((sn->now_us - r->at_us) / 1000000));
        cJSON_AddStringToObject(e, "from", n);
        cJSON_AddNumberToObject(e, "id", r->id);
        cJSON_AddBoolToObject(e, "pki", r->pki);
        hex[0] = '\0';
        for (int i = 0; i < r->key_len && i < 32; i++)
        {
            snprintf(hex + 2 * i, 3, "%02x", r->key[i]);
        }
        cJSON_AddStringToObject(e, "key", hex);
        cJSON_AddStringToObject(e, "cmd", r->cmd);
        cJSON_AddStringToObject(e, "verdict",
                                ml_verdict_word((ml_verdict_t)r->verdict));
        cJSON_AddItemToArray(rec, e);
    }
    free(sn);
}
