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
 * @file mesh_link_pb.c
 * @brief Stream framing + a minimal protobuf wire walker (pure).
 */
#include "mesh_link_pb.h"

#include <string.h>

#define ML_START1 0x94
#define ML_START2 0xC3

enum { RS_WAIT1 = 0, RS_WAIT2, RS_LEN1, RS_LEN2, RS_BODY };

/* wire types */
enum { WT_VARINT = 0, WT_I64 = 1, WT_LEN = 2, WT_I32 = 5 };

/* ---- framing ------------------------------------------------------------ */

void ml_reasm_init(ml_reasm_t *r)
{
    memset(r, 0, sizeof(*r));
}

size_t ml_reasm_byte(ml_reasm_t *r, uint8_t b)
{
    switch (r->state)
    {
        case RS_WAIT1:
            if (b == ML_START1)
            {
                r->state = RS_WAIT2;
            }
            else
            {
                r->loose++;
            }
            return 0;

        case RS_WAIT2:
            if (b == ML_START2)
            {
                r->state = RS_LEN1;
            }
            else
            {
                r->loose++;                  /* the 0x94 was log text */
                r->state = (b == ML_START1) ? RS_WAIT2 : RS_WAIT1;
                if (b != ML_START1)
                {
                    r->loose++;
                }
            }
            return 0;

        case RS_LEN1:
            r->want = (uint16_t)(b << 8);
            r->state = RS_LEN2;
            return 0;

        case RS_LEN2:
            r->want |= b;
            r->got = 0;
            if (r->want > ML_FRAME_MAX)
            {
                r->bad_len++;
                r->state = RS_WAIT1;         /* resync on the next 0x94 */
                return 0;
            }
            if (r->want == 0)
            {
                r->state = RS_WAIT1;
                return 0;                    /* an empty frame: nothing */
            }
            r->state = RS_BODY;
            return 0;

        case RS_BODY:
        default:
            r->body[r->got++] = b;
            if (r->got < r->want)
            {
                return 0;
            }
            r->state = RS_WAIT1;
            return r->want;
    }
}

/* ---- the sync guard -------------------------------------------------------- */

void ml_stream_init(ml_stream_t *s)
{
    memset(s, 0, sizeof(*s));
}

void ml_stream_gap(ml_stream_t *s)
{
    /* a quiet line: the next byte starts a frame (or log text, which in an
     * API session means trouble and desyncs again) */
    if (s->synced && s->r.state != RS_WAIT1)
    {
        s->desyncs++;                        /* a frame stopped half-way */
        s->epoch++;
    }
    ml_reasm_init(&s->r);
    s->synced = true;
}

void ml_stream_lost(ml_stream_t *s)
{
    if (s->synced)
    {
        s->desyncs++;
    }
    s->epoch++;
    s->synced = false;
}

bool ml_stream_confirm(const ml_stream_t *s, uint32_t epoch_at_frame)
{
    return s->synced && s->r.state == RS_WAIT1 && s->epoch == epoch_at_frame;
}

size_t ml_stream_byte(ml_stream_t *s, uint8_t b)
{
    if (!s->synced)
    {
        s->discarded++;
        return 0;
    }

    uint32_t loose = s->r.loose;
    uint32_t bad = s->r.bad_len;
    size_t n = ml_reasm_byte(&s->r, b);

    if (s->r.loose != loose || s->r.bad_len != bad)
    {
        ml_stream_lost(s);                   /* a byte between frames */
        return 0;
    }
    return n;
}

/* ---- the wire walker ---------------------------------------------------- */

typedef struct
{
    const uint8_t *p;
    const uint8_t *end;
    bool ok;
} rd_t;

static bool rd_varint(rd_t *r, uint64_t *v)
{
    uint64_t out = 0;

    for (int shift = 0; shift < 64; shift += 7)
    {
        if (r->p >= r->end)
        {
            r->ok = false;
            return false;
        }
        uint8_t b = *r->p++;
        out |= (uint64_t)(b & 0x7F) << shift;
        if ((b & 0x80) == 0)
        {
            *v = out;
            return true;
        }
    }
    r->ok = false;                           /* more than 10 bytes */
    return false;
}

static bool rd_fixed32(rd_t *r, uint32_t *v)
{
    if (r->end - r->p < 4)
    {
        r->ok = false;
        return false;
    }
    *v = (uint32_t)r->p[0] | ((uint32_t)r->p[1] << 8) |
         ((uint32_t)r->p[2] << 16) | ((uint32_t)r->p[3] << 24);
    r->p += 4;
    return true;
}

/* a length-delimited field: its bytes as a sub-reader */
static bool rd_len(rd_t *r, rd_t *sub)
{
    uint64_t n;

    if (!rd_varint(r, &n))
    {
        return false;
    }
    if (n > (uint64_t)(r->end - r->p))
    {
        r->ok = false;
        return false;
    }
    sub->p = r->p;
    sub->end = r->p + n;
    sub->ok = true;
    r->p += n;
    return true;
}

static bool rd_skip(rd_t *r, uint32_t wt)
{
    uint64_t v;
    rd_t sub;

    switch (wt)
    {
        case WT_VARINT:
            return rd_varint(r, &v);
        case WT_I64:
            if (r->end - r->p < 8)
            {
                r->ok = false;
                return false;
            }
            r->p += 8;
            return true;
        case WT_LEN:
            return rd_len(r, &sub);
        case WT_I32:
            if (r->end - r->p < 4)
            {
                r->ok = false;
                return false;
            }
            r->p += 4;
            return true;
        default:
            r->ok = false;                   /* groups and the rest: never */
            return false;
    }
}

/* a scalar uint32 whatever its wire type (fixed32 or varint) */
static bool rd_u32(rd_t *r, uint32_t wt, uint32_t *v)
{
    uint64_t x;

    if (wt == WT_I32)
    {
        return rd_fixed32(r, v);
    }
    if (wt == WT_VARINT && rd_varint(r, &x))
    {
        *v = (uint32_t)x;
        return true;
    }
    if (wt != WT_VARINT)
    {
        r->ok = false;
    }
    return false;
}

static bool rd_tag(rd_t *r, uint32_t *field, uint32_t *wt)
{
    uint64_t t;

    if (!rd_varint(r, &t))
    {
        return false;
    }
    *field = (uint32_t)(t >> 3);
    *wt = (uint32_t)(t & 7);
    if (*field == 0)
    {
        r->ok = false;                       /* field 0 does not exist */
        return false;
    }
    return true;
}

static bool decode_data(rd_t *r, ml_packet_t *pkt)
{
    uint32_t f;
    uint32_t wt;

    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        if (f == 1 && wt == WT_VARINT)
        {
            (void)rd_u32(r, wt, &pkt->portnum);
        }
        else if (f == 2 && wt == WT_LEN)
        {
            rd_t sub;
            if (rd_len(r, &sub))
            {
                pkt->payload = sub.p;
                pkt->payload_len = (uint16_t)(sub.end - sub.p);
            }
        }
        else if (f == 6 && (wt == WT_I32 || wt == WT_VARINT))
        {
            (void)rd_u32(r, wt, &pkt->request_id);
        }
        else
        {
            (void)rd_skip(r, wt);
        }
    }
    return r->ok;
}

static bool decode_packet(rd_t *r, ml_packet_t *pkt)
{
    uint32_t f;
    uint32_t wt;
    uint32_t b;

    while (r->ok && r->p < r->end && rd_tag(r, &f, &wt))
    {
        rd_t sub;

        switch (f)
        {
            case 1: (void)rd_u32(r, wt, &pkt->from); break;
            case 2: (void)rd_u32(r, wt, &pkt->to); break;
            case 3: (void)rd_u32(r, wt, &pkt->channel); break;
            case 6: (void)rd_u32(r, wt, &pkt->id); break;
            case 7: (void)rd_u32(r, wt, &pkt->rx_time); break;
            case 9: (void)rd_u32(r, wt, &pkt->hop_limit); break;
            case 15: (void)rd_u32(r, wt, &pkt->hop_start); break;
            case 10:
                if (rd_u32(r, wt, &b))
                {
                    pkt->want_ack = (b != 0);
                }
                break;
            case 17:
                if (rd_u32(r, wt, &b))
                {
                    pkt->pki = (b != 0);
                }
                break;
            case 4:
                if (wt == WT_LEN && rd_len(r, &sub))
                {
                    pkt->decoded = true;
                    if (!decode_data(&sub, pkt))
                    {
                        r->ok = false;
                    }
                }
                else if (wt != WT_LEN)
                {
                    r->ok = false;
                }
                break;
            case 16:
                if (wt == WT_LEN && rd_len(r, &sub))
                {
                    size_t n = (size_t)(sub.end - sub.p);
                    if (n > sizeof(pkt->pubkey))
                    {
                        n = sizeof(pkt->pubkey);
                    }
                    memcpy(pkt->pubkey, sub.p, n);
                    pkt->pubkey_len = (uint8_t)n;
                }
                else if (wt != WT_LEN)
                {
                    r->ok = false;
                }
                break;
            default:
                (void)rd_skip(r, wt);       /* encrypted (5) and the rest */
                break;
        }
    }
    return r->ok;
}

bool ml_pb_decode(const uint8_t *buf, size_t len, ml_fromradio_t *out)
{
    rd_t r = { buf, buf + len, true };
    uint32_t f;
    uint32_t wt;

    memset(out, 0, sizeof(*out));
    if (buf == NULL)
    {
        return false;
    }

    while (r.ok && r.p < r.end && rd_tag(&r, &f, &wt))
    {
        rd_t sub;
        uint32_t v;

        if (f == 2 && wt == WT_LEN)
        {
            if (rd_len(&r, &sub))
            {
                memset(&out->pkt, 0, sizeof(out->pkt));
                out->kind = ML_FR_PACKET;
                if (!decode_packet(&sub, &out->pkt))
                {
                    return false;
                }
            }
        }
        else if (f == 3 && wt == WT_LEN)
        {
            if (rd_len(&r, &sub))
            {
                uint32_t sf;
                uint32_t swt;
                out->kind = ML_FR_MY_INFO;
                while (sub.ok && sub.p < sub.end && rd_tag(&sub, &sf, &swt))
                {
                    if (sf == 1)
                    {
                        (void)rd_u32(&sub, swt, &out->value);
                    }
                    else
                    {
                        (void)rd_skip(&sub, swt);
                    }
                }
                if (!sub.ok)
                {
                    return false;
                }
            }
        }
        else if (f == 7 && wt == WT_VARINT)
        {
            if (rd_u32(&r, wt, &v))
            {
                out->kind = ML_FR_CONFIG_COMPLETE;
                out->value = v;
            }
        }
        else if (f == 8 && wt == WT_VARINT)
        {
            if (rd_u32(&r, wt, &v) && v != 0)
            {
                out->kind = ML_FR_REBOOTED;
            }
        }
        else
        {
            (void)rd_skip(&r, wt);           /* id (1) and every other variant */
        }
    }
    return r.ok;
}

/* ---- encode --------------------------------------------------------------- */

typedef struct
{
    uint8_t *p;
    uint8_t *end;
    bool ok;
} wr_t;

static size_t varint_size(uint32_t v)
{
    size_t n = 1;

    while (v >= 0x80)
    {
        v >>= 7;
        n++;
    }
    return n;
}

static void wr_byte(wr_t *w, uint8_t b)
{
    if (w->p >= w->end)
    {
        w->ok = false;
        return;
    }
    *w->p++ = b;
}

static void wr_varint(wr_t *w, uint32_t v)
{
    while (v >= 0x80)
    {
        wr_byte(w, (uint8_t)(v | 0x80));
        v >>= 7;
    }
    wr_byte(w, (uint8_t)v);
}

static void wr_tag(wr_t *w, uint32_t field, uint32_t wt)
{
    wr_varint(w, (field << 3) | wt);
}

static void wr_fixed32(wr_t *w, uint32_t v)
{
    for (int i = 0; i < 4; i++)
    {
        wr_byte(w, (uint8_t)(v >> (8 * i)));
    }
}

/* start a frame whose protobuf body is `body` bytes long */
static void wr_header(wr_t *w, size_t body)
{
    wr_byte(w, ML_START1);
    wr_byte(w, ML_START2);
    wr_byte(w, (uint8_t)(body >> 8));
    wr_byte(w, (uint8_t)body);
}

static size_t wr_done(const wr_t *w, const uint8_t *start)
{
    return w->ok ? (size_t)(w->p - start) : 0;
}

size_t ml_pb_frame_want_config(uint32_t config_id, uint8_t *out, size_t cap)
{
    wr_t w = { out, out + cap, out != NULL };
    size_t body = 1 + varint_size(config_id);

    wr_header(&w, body);
    wr_tag(&w, 3, WT_VARINT);                /* ToRadio.want_config_id */
    wr_varint(&w, config_id);
    return wr_done(&w, out);
}

size_t ml_pb_frame_heartbeat(uint8_t *out, size_t cap)
{
    wr_t w = { out, out + cap, out != NULL };

    wr_header(&w, 2);
    wr_tag(&w, 7, WT_LEN);                   /* ToRadio.heartbeat {} */
    wr_varint(&w, 0);
    return wr_done(&w, out);
}

size_t ml_pb_frame_text(uint32_t to, uint32_t id, uint8_t channel,
                        bool want_ack, const char *text, size_t len,
                        uint8_t *out, size_t cap)
{
    if (text == NULL && len > 0)
    {
        return 0;
    }
    return ml_pb_frame_data(to, id, channel, want_ack, ML_PORT_TEXT,
                            (const uint8_t *)text, len, out, cap);
}

size_t ml_pb_frame_data(uint32_t to, uint32_t id, uint8_t channel,
                        bool want_ack, uint32_t portnum, const uint8_t *payload,
                        size_t len, uint8_t *out, size_t cap)
{
    ml_tx_t tx = { to, id, channel, want_ack, 0, portnum, payload, len };

    return ml_pb_frame_packet(&tx, out, cap);
}

bool ml_pb_routing_error(const uint8_t *payload, size_t len, uint32_t *err)
{
    rd_t r = { payload, payload + len, payload != NULL || len == 0 };
    uint32_t f;
    uint32_t wt;

    *err = 0;
    while (r.ok && r.p < r.end && rd_tag(&r, &f, &wt))
    {
        if (f == 3 && wt == WT_VARINT)
        {
            (void)rd_u32(&r, wt, err);
        }
        else
        {
            (void)rd_skip(&r, wt);
        }
    }
    return r.ok;
}

size_t ml_pb_frame_packet(const ml_tx_t *tx, uint8_t *out, size_t cap)
{
    if (tx == NULL || out == NULL || (tx->payload == NULL && tx->len > 0) ||
        tx->len > ML_TEXT_MAX || tx->hop_limit > 7)
    {
        return 0;
    }

    /* Data { portnum, payload } */
    size_t data = 1 + varint_size(tx->portnum) + 1 + varint_size((uint32_t)tx->len) +
                  tx->len;
    /* MeshPacket { to, [channel], decoded, id, [hop_limit], [want_ack] } */
    size_t pkt = (1 + 4) + (1 + varint_size((uint32_t)data) + data) + (1 + 4);
    if (tx->channel != 0)
    {
        pkt += 1 + varint_size(tx->channel);
    }
    if (tx->hop_limit != 0)
    {
        pkt += 2;
    }
    if (tx->want_ack)
    {
        pkt += 2;
    }
    size_t body = 1 + varint_size((uint32_t)pkt) + pkt;   /* ToRadio.packet */

    if (body > ML_FRAME_MAX)
    {
        return 0;
    }

    wr_t w = { out, out + cap, true };

    wr_header(&w, body);
    wr_tag(&w, 1, WT_LEN);
    wr_varint(&w, (uint32_t)pkt);
    wr_tag(&w, 2, WT_I32);                   /* to */
    wr_fixed32(&w, tx->to);
    if (tx->channel != 0)
    {
        wr_tag(&w, 3, WT_VARINT);
        wr_varint(&w, tx->channel);
    }
    wr_tag(&w, 4, WT_LEN);                   /* decoded */
    wr_varint(&w, (uint32_t)data);
    wr_tag(&w, 1, WT_VARINT);
    wr_varint(&w, tx->portnum);
    wr_tag(&w, 2, WT_LEN);
    wr_varint(&w, (uint32_t)tx->len);
    for (size_t i = 0; i < tx->len; i++)
    {
        wr_byte(&w, tx->payload[i]);
    }
    wr_tag(&w, 6, WT_I32);                   /* id */
    wr_fixed32(&w, tx->id);
    if (tx->hop_limit != 0)
    {
        wr_tag(&w, 9, WT_VARINT);            /* hop_limit */
        wr_varint(&w, tx->hop_limit);
    }
    if (tx->want_ack)
    {
        wr_tag(&w, 10, WT_VARINT);
        wr_varint(&w, 1);
    }
    return wr_done(&w, out);
}
