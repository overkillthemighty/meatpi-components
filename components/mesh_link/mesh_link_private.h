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
#include "mesh_link_nodecfg.h"
#include "mesh_link_pb.h"
#include "mesh_link_report.h"

#define ML_RECENT_MAX 8

typedef struct
{
    bool          enabled;
    bool          reply_refusals;
    uint32_t      heartbeat_s;
    ml_auth_cfg_t auth;
    char          report_to[16];     /* default destination of a report    */
    uint32_t      report_port;       /* PortNum of a report, 256..511        */
    uint8_t       hop_limit;         /* 0 = node default, 1..7               */
    uint8_t       report_retries;    /* fresh re-sends of an un-ACKed report */
    uint32_t      report_ack_s;      /* wait this long for the ACK           */
    uint32_t      report_idle_s;     /* scheduled reports while not active   */
    char          report_active[32]; /* value: > 0 and fresh = car active    */
    ml_rep_dict_t rep;               /* the parsed `report` dictionary      */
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

/** The session state, once per task lap (2026-12-15): status.changed {id:mesh}
 *  on an edge of ready. Any task; never blocks. */
void ml_events_ready(bool ready);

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
    uint32_t challenges;         /* codes issued (2026-12-10)               */
    uint32_t challenges_limited; /* inside the 20 s reply gap: silent       */
    uint32_t challenges_locked;  /* challenge path locked out: silent        */
    uint32_t sent;
    uint32_t send_errors;
    uint32_t handshakes;
    uint32_t heartbeats;
    uint32_t sessions_lost;      /* the node fell back to its text log      */
    uint32_t reports;            /* telemetry frames sent (retries incl.)   */
    uint32_t reports_delivered;  /* ACKed by the destination                */
    uint32_t reports_failed;     /* not ACKed after every retry             */
    uint32_t report_retries;     /* fresh re-sends                          */
    uint32_t reports_skipped;    /* scheduled, but idle and not due         */
    uint32_t report_errors;
    uint32_t last_report_len;
    uint32_t pki_refused;        /* node refused a PKI-only send (2026-12-10) */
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

/** Send @p payload on @p portnum (mesh_link.c). ESP_ERR_INVALID_STATE: no
 *  ready node session. */
esp_err_t ml_send_payload(uint32_t to, uint32_t portnum, const uint8_t *payload,
                          size_t len, bool want_ack, uint32_t *id_out);
void ml_stats_report(bool ok, size_t len);

/** Build and send one telemetry frame (port 256, want_ack) to @p to (NULL
 *  or "" = the `report_to` setting). @p len_out / @p seq_out may be NULL. */
esp_err_t ml_report_send(const char *to, size_t *len_out, uint16_t *seq_out);
void ml_report_init(void);   /* its lock, from mesh_link_init */

/** A scheduled report (the mesh.report action): skipped while the car is
 *  not active and the last report is younger than report_idle_s. */
esp_err_t ml_report_scheduled(const char *to);

/** From the task: a ROUTING_APP packet to us (ACK/NAK of a report), and
 *  the once-per-loop tick (the ACK timeout -> a fresh retry). */
void ml_report_on_routing(uint32_t from, uint32_t request_id, uint32_t error);
void ml_report_tick(int64_t now_us);
void ml_report_counts(ml_stats_t *st);   /* adds its counters to a snapshot */

/** From the task: a ROUTING error from our own node for a PKI-only send:
 *  ends the pending report (a retry cannot help), counts as failed. */
void ml_report_on_pki_refused(uint32_t request_id);

/* ---- the USB serial port (mesh_link_port.c, usb_acm_cli's claim) -------- */

#define ML_CHUNK 128                    /* bytes in one queued chunk        */

typedef struct
{
    uint16_t len;
    uint8_t  data[ML_CHUNK];
} ml_chunk_t;

void ml_port_init(void);                        /* the RX queue. Init time  */
esp_err_t ml_port_claim(void);                  /* start: logs a refusal    */
void ml_port_release(void);                     /* stop: a barrier          */
esp_err_t ml_port_write(const uint8_t *data, size_t len);  /* a whole frame */
bool ml_port_full(void);                        /* the RX queue is full     */
bool ml_port_recv(ml_chunk_t *c, uint32_t wait_ms);  /* false: nothing came */

/* ---- node configuration and PKI-only sends (mesh_link_node.c) ---------- */

void ml_node_reset(void);                       /* a handshake starts       */
void ml_node_feed(const uint8_t *body, size_t len);  /* its frames          */
void ml_node_ready(void);                       /* config complete: publish */
void ml_node_info(ml_nodecfg_t *out, uint16_t *warnings);  /* last handshake */

void ml_pki_apply(ml_tx_t *tx);                 /* tx->pki / tx->pubkey     */
void ml_pki_sent(uint32_t id, uint32_t to, bool pki);  /* BEFORE the write  */
void ml_pki_unsent(uint32_t id);                /* the write failed         */
void ml_routing_seen(uint32_t my_node, uint32_t from, uint32_t request_id,
                     uint32_t error, uint32_t transport);  /* every ROUTING to us */
void ml_pki_counts(ml_stats_t *st);
void ml_log_start_warnings(const ml_config_t *cfg);

/** "!hex" / decimal / allow-list name / "last" -> node. */
bool ml_resolve_to(const char *s, uint32_t *node);
