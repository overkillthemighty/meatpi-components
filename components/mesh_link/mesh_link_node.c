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
 * @file mesh_link_node.c
 * @brief The engine's glue for the node's configuration and for PKI-only
 *        sends (2026-12-10). The logic is in the pure mesh_link_nodecfg.c
 *        and mesh_link_pki.c; this file holds their state and logs.
 */
#include <string.h>

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"

#include "mesh_link_nodecfg.h"
#include "mesh_link_pki.h"
#include "mesh_link_private.h"

static const char *TAG = "mesh_link";

/* the handshake's own copy (task only), and the published one */
static ml_nodecfg_t s_work;
static ml_nodecfg_t s_pub;
static uint16_t s_pub_warn;
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* written by every sending task and read by the mesh_link task: only under
 * s_sent_mux, briefly */
static ml_sent_t s_sent;
static portMUX_TYPE s_sent_mux = portMUX_INITIALIZER_UNLOCKED;
static ml_pki_warn_t s_warn;
static volatile uint32_t s_refused;

/* ---- node configuration ---------------------------------------------------- */

void ml_node_reset(void)
{
    ml_nodecfg_init(&s_work);
}

void ml_node_feed(const uint8_t *body, size_t len)
{
    (void)ml_nodecfg_feed(&s_work, body, len);
}

void ml_node_ready(void)
{
    char words[160];
    uint16_t m = ml_nodecfg_warnings(&s_work);
    unsigned n = ml_nodecfg_list(m, words, sizeof(words));

    portENTER_CRITICAL(&s_mux);
    s_pub = s_work;
    s_pub_warn = m;
    portEXIT_CRITICAL(&s_mux);

    ESP_LOGI(TAG, "node firmware %s, %u configuration warning%s%s%s",
             s_work.fw[0] ? s_work.fw : "?", n, n == 1 ? "" : "s",
             n ? ": " : "", words);
}

void ml_node_info(ml_nodecfg_t *out, uint16_t *warnings)
{
    portENTER_CRITICAL(&s_mux);
    *out = s_pub;
    *warnings = s_pub_warn;
    portEXIT_CRITICAL(&s_mux);
}

/* ---- PKI-only sends ---------------------------------------------------------- */

void ml_pki_apply(ml_tx_t *tx)
{
    tx->pki = ml_pki_for(&ml_settings_config()->auth, tx->to, &tx->pubkey);
}

void ml_pki_sent(uint32_t id, uint32_t to, bool pki)
{
    if (!pki)
    {
        return;                               /* no PKI, no PKI refusal */
    }
    portENTER_CRITICAL(&s_sent_mux);
    ml_sent_note(&s_sent, id, to, esp_timer_get_time());
    portEXIT_CRITICAL(&s_sent_mux);
}

void ml_pki_unsent(uint32_t id)
{
    portENTER_CRITICAL(&s_sent_mux);
    ml_sent_drop(&s_sent, id);
    portEXIT_CRITICAL(&s_sent_mux);
}

void ml_routing_seen(uint32_t my_node, uint32_t from, uint32_t request_id,
                     uint32_t error, uint32_t transport)
{
    uint32_t to = 0;
    uint32_t skipped = 0;
    char dest[12];

    /* a refusal error that claims to come from our own node is the node
     * refusing a PKI-only send of ours, or a forgery: either it passes
     * ml_pki_refusal_accept() or it is dropped (never a NAK, never counted) */
    if (!ml_pki_is_refusal(error) || my_node == 0 || from != my_node)
    {
        ml_report_on_routing(from, request_id, error);
        return;
    }

    portENTER_CRITICAL(&s_sent_mux);
    bool real = ml_pki_refusal_accept(&s_sent, my_node, from, request_id,
                                      error, transport,
                                      esp_timer_get_time(), &to);
    portEXIT_CRITICAL(&s_sent_mux);
    if (!real)
    {
        return;
    }

    s_refused++;
    ml_report_on_pki_refused(request_id);     /* ends it: no retry storm */
    if (ml_pki_warn_due(&s_warn, esp_timer_get_time(), &skipped))
    {
        ml_node_str(to, dest, sizeof(dest));
        ESP_LOGW(TAG, "node refused a PKI-only send to %s (routing error %u): "
                 "it has no matching key for it (%u more since the last note)",
                 dest, (unsigned)error, (unsigned)skipped);
    }
}

void ml_pki_counts(ml_stats_t *st)
{
    st->pki_refused = s_refused;
}

/* ---- start-up notes ------------------------------------------------------------ */

void ml_log_start_warnings(const ml_config_t *cfg)
{
    for (int i = 0; i < cfg->auth.n_allow; i++)
    {
        if (!cfg->auth.allow[i].key_set)
        {
            /* PKI then proves only "the key the node stored for that number",
             * which it learned from a NodeInfo, possibly a forged one */
            ESP_LOGW(TAG, "allow '%s' has no pinned key: pin it (GET /api/mesh "
                     "recent[].key)", cfg->auth.allow[i].name);
        }
    }
}
