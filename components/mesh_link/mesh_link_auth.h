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
 * @file mesh_link_auth.h
 * @brief Who may command the device over the mesh, and when (pure).
 *
 * A text DM becomes a command only if, in this order:
 *   1. it is a decoded text DM to our own node (anything else: ignored);
 *   2. its sender's node number is on the allow-list (else: dropped
 *      silently, a stranger gets no answer);
 *   3. it arrived PKI-encrypted (require_pki), and with the pinned public
 *      key when the sender has one: a channel key proves nothing about the
 *      sender, a PKI DM is bound to the sender's key;
 *   4. it parses as `WORD [args...] [epoch]`;
 *   5. WORD is an open command (no time needed) or carries an epoch that is
 *      within +-window of our clock, not older than this boot's first valid
 *      clock (a reboot empties the replay memory, and everything queued
 *      before it is stale), strictly newer than the sender's last accepted
 *      command (one timed command per second per sender), and (sender,
 *      packet id) was not seen yet. Or, 2026-12-10, a challenge code
 *      (mesh_link_chal.h): a timed word without a time is answered with a
 *      6-digit code, and the word with that code appended runs. A command that would have to be cut
 *      (over 200 bytes, 24 words, or 47 characters of args) is FORMAT.
 * The packet id is inside the encryption nonce, so a replay is always the
 * same id: the seen-list catches it inside the window, the time outside it.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "mesh_link_chal.h"
#include "mesh_link_pb.h"

#define ML_ALLOW_MAX  4
#define ML_SEEN_MAX   16
#define ML_WORD_MAX   16     /* command word incl. NUL                  */
#define ML_ARGS_MAX   48     /* = event_manager's string value limit    */

typedef struct
{
    char     name[16];
    uint32_t node;
    uint8_t  key[32];
    bool     key_set;        /* false: any key, but still PKI if required */
} ml_sender_t;

typedef struct
{
    ml_sender_t allow[ML_ALLOW_MAX];
    uint8_t     n_allow;
    bool        require_pki;
    uint32_t    window_s;
    char        open_cmds[64];   /* comma list, no time needed ("S,PING")  */
    char        commands[128];   /* comma list of known words; "" = any    */
} ml_auth_cfg_t;

typedef struct
{
    uint32_t from;
    uint32_t id;
} ml_seen_t;

typedef struct
{
    ml_seen_t seen[ML_SEEN_MAX];
    uint8_t   seen_next;
    int64_t   last_t[ML_ALLOW_MAX];
    int64_t   boot_epoch;        /* first valid clock this boot; 0 = none */
    ml_chal_t chal[ML_ALLOW_MAX];  /* one pending challenge per sender   */
} ml_auth_state_t;

typedef enum
{
    ML_V_ACCEPT = 0,
    ML_V_IGNORE,             /* not a text DM to us                       */
    ML_V_STRANGER,           /* sender not allowed: no reply              */
    ML_V_NOT_PKI,
    ML_V_KEY,                /* PKI, but not the pinned key               */
    ML_V_FORMAT,             /* empty, bad word, or too long          */
    ML_V_UNKNOWN_CMD,
    ML_V_NO_CLOCK,
    ML_V_STALE,
    ML_V_FUTURE,
    ML_V_BEFORE_BOOT,
    ML_V_REPLAY,
    ML_V_CHALLENGE,          /* timed word, no time: code issued (2026-12-10) */
    ML_V_CHAL_LIMIT,         /* asked again within 20 s: silent           */
    ML_V_BAD_CODE,           /* wrong, expired, used or mismatched code   */
    ML_V_LOCKED,             /* 3 bad answers: challenge path locked      */
    ML_V_LOCK_NOTICE,        /* the one reply per lockout                 */
} ml_verdict_t;

typedef struct
{
    char    cmd[ML_WORD_MAX];    /* upper-case                            */
    char    args[ML_ARGS_MAX];   /* the words between cmd and the epoch   */
    int64_t t;                   /* 0 when none                           */
    int     sender;              /* index in cfg->allow, -1 = stranger    */
    uint32_t code;               /* CHALLENGE: the code; LOCK_NOTICE: minutes */
} ml_cmd_t;

void ml_auth_state_init(ml_auth_state_t *st);

ml_verdict_t ml_auth_check(const ml_auth_cfg_t *cfg, ml_auth_state_t *st,
                           const ml_packet_t *pkt, uint32_t my_node,
                           int64_t now, bool clock_valid, int64_t now_us,
                           ml_rng_fn rng, ml_cmd_t *out);

/** The DM text to send back for a verdict. false = send nothing: stale,
 *  replay and before_boot (a rebroadcast must not make the car transmit),
 *  and a refusal when `reply_refusals` is off. A challenge is always
 *  answered. */
bool ml_reply_text(ml_verdict_t v, bool reply_refusals, const ml_cmd_t *c,
                   char *buf, size_t cap);

/** Short reason word for logs, the API and refusal replies. */
const char *ml_verdict_word(ml_verdict_t v);

/** "!1a2b3c9c" or "439041180" -> node number. false = not a node id. */
bool ml_parse_node(const char *s, uint32_t *out);

/** A public key -> 32 bytes: 64 hex digits, or base64 as the Meshtastic app
 *  shows it (Security > Public Key: 43 characters and '='). Spaces around
 *  it are ignored. false = neither form. */
bool ml_parse_key(const char *key, uint8_t out[32]);

/** "!1a2b3c9c" (buf >= 10). */
void ml_node_str(uint32_t node, char *buf, size_t cap);
