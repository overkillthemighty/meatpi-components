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
 * @file mesh_link_pb.h
 * @brief Meshtastic stream API framing and the few protobuf fields mesh_link
 *        uses (pure, host-tested, no allocation).
 *
 * Stream framing: 0x94 0xC3, a big-endian 16-bit length (max 512), then a
 * ToRadio / FromRadio protobuf. Bytes outside a frame are the node's text
 * log. The decoder walks the wire format and keeps only what mesh_link
 * needs (a packet's header, its text, my node number, config complete);
 * every other field and FromRadio variant is skipped by its tag, so newer
 * node firmware adds nothing to parse. Field numbers: meshtastic/protobufs
 * mesh.proto, checked against the 2.8.1 node on 2026-12-09.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ML_FRAME_MAX     512   /* the stream API's largest frame body  */
#define ML_TEXT_MAX      200   /* our cap for one text DM's payload    */
#define ML_PORT_TEXT     1     /* PortNum TEXT_MESSAGE_APP             */
#define ML_PORT_ROUTING  5     /* PortNum ROUTING_APP                  */
#define ML_NODE_BCAST    0xFFFFFFFFu
#define ML_WANT_NO_NODES 69420u  /* want_config_id: config, no NodeDB   */

/* ---- framing ------------------------------------------------------------ */

typedef struct
{
    uint8_t  state;
    uint16_t want;               /* body length of the frame in progress */
    uint16_t got;
    uint8_t  body[ML_FRAME_MAX];
    uint32_t loose;              /* bytes outside frames (node log text) */
    uint32_t bad_len;            /* a length over ML_FRAME_MAX: resynced */
} ml_reasm_t;

void ml_reasm_init(ml_reasm_t *r);

/** Feed one byte. Returns the body length when a frame just completed (the
 *  body is r->body, valid until the next call), else 0. */
size_t ml_reasm_byte(ml_reasm_t *r, uint8_t b);

/* ---- FromRadio decode --------------------------------------------------- */

typedef enum
{
    ML_FR_OTHER = 0,          /* a variant mesh_link ignores              */
    ML_FR_PACKET,
    ML_FR_MY_INFO,
    ML_FR_CONFIG_COMPLETE,
    ML_FR_REBOOTED,
} ml_fr_kind_t;

typedef struct
{
    uint32_t from;
    uint32_t to;
    uint32_t id;
    uint32_t channel;
    uint32_t rx_time;
    uint32_t hop_limit;
    uint32_t hop_start;
    bool     want_ack;
    bool     pki;                /* pki_encrypted                        */
    uint8_t  pubkey[32];         /* the sender's key, when pki           */
    uint8_t  pubkey_len;
    bool     decoded;            /* false: the node could not decrypt it */
    uint32_t portnum;
    const uint8_t *payload;      /* points into the frame body           */
    uint16_t payload_len;
    uint32_t request_id;
} ml_packet_t;

typedef struct
{
    ml_fr_kind_t kind;
    uint32_t     value;          /* my_node_num / config_complete_id     */
    ml_packet_t  pkt;            /* ML_FR_PACKET only                    */
} ml_fromradio_t;

/** Decode one frame body. false = malformed (truncated field, bad wire
 *  type); an unknown field or variant is not an error. */
bool ml_pb_decode(const uint8_t *buf, size_t len, ml_fromradio_t *out);

/* ---- ToRadio encode (each returns the FRAMED length, 0 = no room) ------- */

size_t ml_pb_frame_want_config(uint32_t config_id, uint8_t *out, size_t cap);
size_t ml_pb_frame_heartbeat(uint8_t *out, size_t cap);

/** A text DM (or broadcast with to = ML_NODE_BCAST). `len` <= ML_TEXT_MAX.
 *  The node picks PKI by itself when it holds the destination's key. */
size_t ml_pb_frame_text(uint32_t to, uint32_t id, uint8_t channel,
                        bool want_ack, const char *text, size_t len,
                        uint8_t *out, size_t cap);
