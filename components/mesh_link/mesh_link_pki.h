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
 * @file mesh_link_pki.h
 * @brief PKI-only sends and their refusals (pure, host-tested, 2026-12-10).
 *
 * Meshtastic honours a client-set `pki_encrypted` on a ToRadio packet: a
 * node that cannot PKI-encrypt (no key for the destination) answers with a
 * routing error instead of falling back to the channel key, and when the
 * client also sets `public_key` that differs from the key the node holds
 * for the destination, it refuses too. mesh_link sets both on every unicast
 * while `require_pki` is on (default), so a reply or a report never leaves
 * under the shared channel key.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_link_auth.h"

/* Routing.Error values that mean "the node refused to send it PKI" */
#define ML_ROUTING_PKI_FAILED          34
#define ML_ROUTING_PKI_UNKNOWN_PUBKEY  35
#define ML_ROUTING_PKI_SEND_FAIL_PUBKEY 39

bool ml_pki_is_refusal(uint32_t routing_error);

/** Whether a unicast to @p to is sent PKI-only, and the key to pin: *pubkey
 *  is the allow-list key of @p to (32 bytes inside @p cfg) or NULL. Never
 *  PKI for a broadcast, or with require_pki off. */
bool ml_pki_for(const ml_auth_cfg_t *cfg, uint32_t to, const uint8_t **pubkey);

/** Settings rule: with require_pki on, an `allow` item needs a key. Returns
 *  true and writes the sentence to @p err when @p key is empty and
 *  @p require_pki is on. */
bool ml_pki_key_refused(bool require_pki, const char *name, const char *key,
                        char *err, size_t err_len);

/* the last PKI-only packets we sent: id -> destination and send time; a
 * refusal is believed only for one of these, and only soon after */
#define ML_SENT_MAX 8
#define ML_REFUSAL_WINDOW_US (5LL * 1000 * 1000)

typedef struct
{
    uint32_t id[ML_SENT_MAX];
    uint32_t to[ML_SENT_MAX];
    int64_t  at_us[ML_SENT_MAX];
    uint8_t  next;
} ml_sent_t;

void ml_sent_note(ml_sent_t *s, uint32_t id, uint32_t to, int64_t at_us);
void ml_sent_drop(ml_sent_t *s, uint32_t id);   /* the write failed */
bool ml_sent_find(const ml_sent_t *s, uint32_t id, uint32_t *to,
                  int64_t *at_us);

/** Review 2026-12-10: is this ROUTING packet really the node refusing a
 *  PKI-only send of ours? A look-alike is easy to forge (our packet id is
 *  in the clear header; a misaligned serial frame can fake one), so ALL
 *  must hold: a refusal error (34/35/39), from our own node, a request_id
 *  we sent PKI-only no more than ML_REFUSAL_WINDOW_US ago, and
 *  transport_mechanism INTERNAL (0): the node marks what it receives over
 *  the air or from MQTT; its own NAKs are INTERNAL. NOT proof against
 *  another client of the same node (the node keeps a client's transport
 *  value as sent); that client controls the node anyway. *to gets the
 *  destination when true. */
bool ml_pki_refusal_accept(const ml_sent_t *s, uint32_t my_node, uint32_t from,
                           uint32_t request_id, uint32_t error,
                           uint32_t transport, int64_t now_us, uint32_t *to);

/* one WARN per ML_PKI_WARN_US, however many refusals arrive */
#define ML_PKI_WARN_US (60LL * 1000 * 1000)

typedef struct
{
    int64_t  at_us;                /* the last warning; 0 = none yet     */
    uint32_t suppressed;           /* refusals since then                */
} ml_pki_warn_t;

/** true when this refusal should be logged now. @p skipped (may be NULL)
 *  gets the refusals suppressed since the last log line. */
bool ml_pki_warn_due(ml_pki_warn_t *w, int64_t now_us, uint32_t *skipped);
