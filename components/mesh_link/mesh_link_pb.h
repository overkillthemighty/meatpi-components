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

/* ---- the sync guard (review 2026-12-09) ------------------------------------
 * The node streams other people's packet payloads raw, so a payload can hold
 * a complete forged frame. The reassembler must therefore never "hunt" for a
 * start inside live data: it may (re)start only at a quiet gap in the stream
 * (the node writes each frame in one burst; a gap >= ML_GAP_MS is a frame
 * boundary no payload can fake). Once synced, the stream is frames back to
 * back: one byte outside a frame or a bad length means alignment was lost,
 * and so does any bytes the caller knows were dropped. Until the next gap,
 * every byte is discarded and no frame comes out. */
#define ML_GAP_MS 500   /* far above any in-frame pause (a 512 B frame takes
                           45 ms at 115200), far below the node's packet
                           spacing (seconds) */

typedef struct
{
    ml_reasm_t r;
    bool       synced;
    uint32_t   epoch;            /* bumped on every loss of alignment     */
    uint32_t   desyncs;          /* times alignment was lost              */
    uint32_t   discarded;        /* bytes dropped while not synced        */
} ml_stream_t;

void ml_stream_init(ml_stream_t *s);           /* not synced            */
void ml_stream_gap(ml_stream_t *s);            /* idle >= ML_GAP_MS     */
void ml_stream_lost(ml_stream_t *s);           /* bytes were dropped    */

/** Like ml_reasm_byte(), but only while synced; frame body in s->r.body. */
size_t ml_stream_byte(ml_stream_t *s, uint8_t b);

/* Confirm at the END too (re-review 2026-12-09): bytes can also be lost
 * before they reach us, silently (a UART overrun during a flash stall), and
 * a WiCAN-side quiet is not proof of a node-side boundary. A frame that
 * came out of misaligned data is always followed by the rest of the real
 * frame it sat in (the node writes id / rx_time after the payload), which
 * breaks alignment before the line goes quiet. So a frame that matters is
 * held, and trusted only if, at the next quiet gap and BEFORE
 * ml_stream_gap(), the stream is still synced, between frames, and in the
 * same epoch as when the frame came out. */
bool ml_stream_confirm(const ml_stream_t *s, uint32_t epoch_at_frame);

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
    uint32_t transport;          /* MeshPacket.transport_mechanism (21);
                                  * 0 = INTERNAL (the node's own) or absent */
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

/** Length to cut `s` (len bytes) to: <= ML_TEXT_MAX, never inside a UTF-8
 *  sequence. */
size_t ml_utf8_cut(const char *s, size_t len);

/** A text DM (or broadcast with to = ML_NODE_BCAST). `len` <= ML_TEXT_MAX.
 *  The node picks PKI by itself when it holds the destination's key. */
size_t ml_pb_frame_text(uint32_t to, uint32_t id, uint8_t channel,
                        bool want_ack, const char *text, size_t len,
                        uint8_t *out, size_t cap);

/** One packet to send, all options (2026-12-10). hop_limit 0 = the node's
 *  configured default; 1..7 asks for that many hops. */
typedef struct
{
    uint32_t       to;
    uint32_t       id;
    uint8_t        channel;
    bool           want_ack;
    uint8_t        hop_limit;
    uint32_t       portnum;
    const uint8_t *payload;
    size_t         len;
    /* PKI-only send (2026-12-10): pki sets MeshPacket.pki_encrypted, so the
     * node must PKI-encrypt or refuse (it never falls back to the channel
     * key); pubkey (NULL or 32 bytes) is the destination's pinned key: the
     * node refuses when its stored key differs. Never for a broadcast. */
    bool           pki;
    const uint8_t *pubkey;
} ml_tx_t;

size_t ml_pb_frame_packet(const ml_tx_t *tx, uint8_t *out, size_t cap);

/** A ROUTING_APP payload's error_reason (Routing field 3; absent = 0 =
 *  NONE, i.e. an ACK). false = malformed. */
bool ml_pb_routing_error(const uint8_t *payload, size_t len, uint32_t *err);

/** The same for any port (binary payload, e.g. a report on port 256). */
size_t ml_pb_frame_data(uint32_t to, uint32_t id, uint8_t channel,
                        bool want_ack, uint32_t portnum, const uint8_t *payload,
                        size_t len, uint8_t *out, size_t cap);
