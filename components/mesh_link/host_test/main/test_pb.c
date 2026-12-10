/**
 * @file test_pb.c
 * @brief mesh_link_pb: framing, decode of real 2.8.1 frames, byte-exact
 *        encoders against the official protobuf serializer.
 */
#include <string.h>

#include "unity.h"

#include "mesh_link_pb.h"
#include "test_vectors.h"

static const uint8_t HELLO_KEY[32] =
{
    0x5e, 0x1f, 0x2a, 0x7c, 0x3b, 0x9d, 0x4e, 0x60, 0x81, 0x72, 0xa3, 0xb4,
    0xc5, 0xd6, 0xe7, 0xf8, 0x09, 0x12, 0xa3, 0xb4, 0xc5, 0xd6, 0xe7, 0xf8,
    0x09, 0x1a, 0x2b, 0x3c, 0x4d, 0x5e, 0x6f, 0x0a,
};

/* feed a whole buffer; returns how many frames completed, last body kept */
static int feed(ml_reasm_t *r, const uint8_t *b, size_t n, size_t *last_len)
{
    int frames = 0;

    for (size_t i = 0; i < n; i++)
    {
        size_t got = ml_reasm_byte(r, b[i]);
        if (got)
        {
            frames++;
            *last_len = got;
        }
    }
    return frames;
}

static void test_reasm_frames_and_log_text(void)
{
    static ml_reasm_t r;
    uint8_t stream[64];
    size_t n = 0;
    size_t last = 0;

    ml_reasm_init(&r);
    memcpy(stream + n, "INFO log\r\n", 10);              /* log text */
    n += 10;
    stream[n++] = 0x94;                                  /* stray 0x94 */
    stream[n++] = 'x';
    memcpy(stream + n, TX_HEARTBEAT, sizeof(TX_HEARTBEAT));
    n += sizeof(TX_HEARTBEAT);
    memcpy(stream + n, TX_WANT_CONFIG, sizeof(TX_WANT_CONFIG));
    n += sizeof(TX_WANT_CONFIG);

    TEST_ASSERT_EQUAL_INT(2, feed(&r, stream, n, &last));
    TEST_ASSERT_EQUAL_UINT(sizeof(TX_WANT_CONFIG) - 4, last);
    TEST_ASSERT_EQUAL_MEMORY(TX_WANT_CONFIG + 4, r.body, last);
    TEST_ASSERT_EQUAL_UINT32(12, r.loose);               /* 10 + 0x94 + x */
}

static void test_reasm_bad_length_resyncs(void)
{
    static ml_reasm_t r;
    const uint8_t bad[] = { 0x94, 0xC3, 0x02, 0x01 };    /* 513 > max */
    size_t last = 0;

    ml_reasm_init(&r);
    TEST_ASSERT_EQUAL_INT(0, feed(&r, bad, sizeof(bad), &last));
    TEST_ASSERT_EQUAL_UINT32(1, r.bad_len);
    TEST_ASSERT_EQUAL_INT(1, feed(&r, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &last));

    /* an empty frame completes nothing and does not stall the next one */
    const uint8_t empty[] = { 0x94, 0xC3, 0x00, 0x00 };
    TEST_ASSERT_EQUAL_INT(0, feed(&r, empty, sizeof(empty), &last));
    TEST_ASSERT_EQUAL_INT(1, feed(&r, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &last));

    /* 0x94 0x94 0xC3: the second 0x94 starts the frame */
    const uint8_t dbl[] = { 0x94 };
    TEST_ASSERT_EQUAL_INT(0, feed(&r, dbl, 1, &last));
    TEST_ASSERT_EQUAL_INT(1, feed(&r, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &last));
}

static void test_decode_hello_pki_dm(void)
{
    static ml_fromradio_t fr;

    TEST_ASSERT_TRUE(ml_pb_decode(FR_HELLO_PKI, sizeof(FR_HELLO_PKI), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_PACKET, fr.kind);
    TEST_ASSERT_EQUAL_HEX32(0x1a2b3c9c, fr.pkt.from);
    TEST_ASSERT_EQUAL_HEX32(0x2c3d4e5f, fr.pkt.to);
    TEST_ASSERT_EQUAL_UINT32(1354162049u, fr.pkt.id);
    TEST_ASSERT_EQUAL_UINT32(1796871725u, fr.pkt.rx_time);
    TEST_ASSERT_EQUAL_UINT32(7, fr.pkt.hop_start);
    TEST_ASSERT_EQUAL_UINT32(7, fr.pkt.hop_limit);
    TEST_ASSERT_TRUE(fr.pkt.want_ack);
    TEST_ASSERT_TRUE(fr.pkt.pki);
    TEST_ASSERT_EQUAL_UINT8(32, fr.pkt.pubkey_len);
    TEST_ASSERT_EQUAL_MEMORY(HELLO_KEY, fr.pkt.pubkey, 32);
    TEST_ASSERT_TRUE(fr.pkt.decoded);
    TEST_ASSERT_EQUAL_UINT32(ML_PORT_TEXT, fr.pkt.portnum);
    TEST_ASSERT_EQUAL_UINT16(5, fr.pkt.payload_len);
    TEST_ASSERT_EQUAL_MEMORY("Hello", fr.pkt.payload, 5);
}

static void test_decode_transport_mechanism(void)
{
    static ml_fromradio_t fr;

    /* the node marks what it received (field 21: LORA = 1); a broadcast
     * vector without the field, and our own locally made NAKs, read 0 */
    TEST_ASSERT_TRUE(ml_pb_decode(FR_HELLO_PKI, sizeof(FR_HELLO_PKI), &fr));
    TEST_ASSERT_EQUAL_UINT32(1, fr.pkt.transport);
    TEST_ASSERT_TRUE(ml_pb_decode(FR_ROUTING_ACK, sizeof(FR_ROUTING_ACK), &fr));
    TEST_ASSERT_EQUAL_UINT32(1, fr.pkt.transport);
    TEST_ASSERT_TRUE(ml_pb_decode(FR_BROADCAST, sizeof(FR_BROADCAST), &fr));
    TEST_ASSERT_EQUAL_UINT32(0, fr.pkt.transport);

    /* MQTT (5) and API (7), as a packet with only that field */
    const uint8_t mqtt[] = { 0x12, 0x03, 0xa8, 0x01, 0x05 };
    const uint8_t api[] = { 0x12, 0x03, 0xa8, 0x01, 0x07 };
    TEST_ASSERT_TRUE(ml_pb_decode(mqtt, sizeof(mqtt), &fr));
    TEST_ASSERT_EQUAL_UINT32(5, fr.pkt.transport);
    TEST_ASSERT_TRUE(ml_pb_decode(api, sizeof(api), &fr));
    TEST_ASSERT_EQUAL_UINT32(7, fr.pkt.transport);
}

static void test_decode_ha_dm_and_routing_ack(void)
{
    static ml_fromradio_t fr;
    const char *txt = "WiCAN mesh test 1 from HA (coding session)";

    TEST_ASSERT_TRUE(ml_pb_decode(FR_HA_DM_PKI, sizeof(FR_HA_DM_PKI), &fr));
    TEST_ASSERT_EQUAL_HEX32(0x3e4f5038, fr.pkt.from);
    TEST_ASSERT_EQUAL_UINT32(3616744782u, fr.pkt.id);
    TEST_ASSERT_TRUE(fr.pkt.pki);
    TEST_ASSERT_EQUAL_UINT16(strlen(txt), fr.pkt.payload_len);
    TEST_ASSERT_EQUAL_MEMORY(txt, fr.pkt.payload, strlen(txt));

    TEST_ASSERT_TRUE(ml_pb_decode(FR_ROUTING_ACK, sizeof(FR_ROUTING_ACK), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_PACKET, fr.kind);
    TEST_ASSERT_EQUAL_UINT32(ML_PORT_ROUTING, fr.pkt.portnum);
    TEST_ASSERT_EQUAL_UINT32(4040969971u, fr.pkt.request_id);
    TEST_ASSERT_FALSE(fr.pkt.pki);

    TEST_ASSERT_TRUE(ml_pb_decode(FR_BROADCAST, sizeof(FR_BROADCAST), &fr));
    TEST_ASSERT_EQUAL_HEX32(ML_NODE_BCAST, fr.pkt.to);
    TEST_ASSERT_EQUAL_MEMORY("hello all", fr.pkt.payload, 9);
}

static void test_decode_session_variants(void)
{
    static ml_fromradio_t fr;

    TEST_ASSERT_TRUE(ml_pb_decode(FR_MY_INFO, sizeof(FR_MY_INFO), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_MY_INFO, fr.kind);
    TEST_ASSERT_EQUAL_UINT32(742215263u, fr.value);

    TEST_ASSERT_TRUE(ml_pb_decode(FR_CONFIG_COMPLETE, sizeof(FR_CONFIG_COMPLETE), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_CONFIG_COMPLETE, fr.kind);
    TEST_ASSERT_EQUAL_UINT32(ML_WANT_NO_NODES, fr.value);

    TEST_ASSERT_TRUE(ml_pb_decode(FR_REBOOTED, sizeof(FR_REBOOTED), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_REBOOTED, fr.kind);

    /* queueStatus, and FromRadio field 19 (newer than our protobufs) */
    TEST_ASSERT_TRUE(ml_pb_decode(FR_QUEUE_STATUS, sizeof(FR_QUEUE_STATUS), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_OTHER, fr.kind);
    TEST_ASSERT_TRUE(ml_pb_decode(FR_UNKNOWN_VARIANT, sizeof(FR_UNKNOWN_VARIANT), &fr));
    TEST_ASSERT_EQUAL_INT(ML_FR_OTHER, fr.kind);
}

static void test_decode_truncated_never_overruns(void)
{
    static ml_fromradio_t fr;
    static uint8_t copy[sizeof(FR_HA_DM_PKI)];

    /* every prefix: a heap/stack copy of exactly that length, so an overrun
     * would read past it (the payload pointer must stay inside too) */
    for (size_t n = 0; n < sizeof(FR_HA_DM_PKI); n++)
    {
        memcpy(copy, FR_HA_DM_PKI, n);
        bool ok = ml_pb_decode(copy, n, &fr);
        if (ok && fr.pkt.payload != NULL)
        {
            TEST_ASSERT_TRUE(fr.pkt.payload >= copy);
            TEST_ASSERT_TRUE(fr.pkt.payload + fr.pkt.payload_len <= copy + n);
        }
    }
    /* a truncated packet is not "ok" */
    TEST_ASSERT_FALSE(ml_pb_decode(FR_HA_DM_PKI, sizeof(FR_HA_DM_PKI) - 3, &fr));
    /* wire type 3 (group) is refused */
    const uint8_t grp[] = { 0x0B };
    TEST_ASSERT_FALSE(ml_pb_decode(grp, 1, &fr));
    TEST_ASSERT_FALSE(ml_pb_decode(NULL, 0, &fr));
}

static void test_encode_byte_exact(void)
{
    uint8_t out[300];

    TEST_ASSERT_EQUAL_UINT(sizeof(TX_WANT_CONFIG),
                           ml_pb_frame_want_config(ML_WANT_NO_NODES, out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(TX_WANT_CONFIG, out, sizeof(TX_WANT_CONFIG));

    TEST_ASSERT_EQUAL_UINT(sizeof(TX_HEARTBEAT), ml_pb_frame_heartbeat(out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(TX_HEARTBEAT, out, sizeof(TX_HEARTBEAT));

    TEST_ASSERT_EQUAL_UINT(sizeof(TX_TEXT_ACK),
                           ml_pb_frame_text(0x1a2b3c9c, 0x01020304, 0, true, "LOCK ok", 7,
                                            out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(TX_TEXT_ACK, out, sizeof(TX_TEXT_ACK));

    char x[ML_TEXT_MAX + 1];
    memset(x, 'x', sizeof(x));
    TEST_ASSERT_EQUAL_UINT(sizeof(TX_TEXT_BCAST_CH2_200),
                           ml_pb_frame_text(ML_NODE_BCAST, 7, 2, false, x, ML_TEXT_MAX,
                                            out, sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(TX_TEXT_BCAST_CH2_200, out, sizeof(TX_TEXT_BCAST_CH2_200));
}

static void test_encode_refusals(void)
{
    uint8_t out[300];
    char x[ML_TEXT_MAX + 1];

    memset(x, 'x', sizeof(x));
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_text(1, 1, 0, false, x, ML_TEXT_MAX + 1,
                                               out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_text(1, 1, 0, false, "abc", 3, out, 10));
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_text(1, 1, 0, false, NULL, 3, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_want_config(1, out, 5));
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_heartbeat(NULL, 0));
}

/* ---- the sync guard: a forged frame inside a payload never comes out ---- */

static uint8_t s_framed[600];

static size_t frame_of(const uint8_t *body, size_t n)
{
    s_framed[0] = 0x94;
    s_framed[1] = 0xC3;
    s_framed[2] = (uint8_t)(n >> 8);
    s_framed[3] = (uint8_t)n;
    memcpy(s_framed + 4, body, n);
    return n + 4;
}

/* feed through the guard; count frames, remember whether a decoded frame was
 * the forged one (a DM from the allowed sender) */
static int sfeed(ml_stream_t *s, const uint8_t *b, size_t n, bool *forged)
{
    static ml_fromradio_t fr;
    int frames = 0;

    for (size_t i = 0; i < n; i++)
    {
        size_t got = ml_stream_byte(s, b[i]);
        if (got)
        {
            frames++;
            if (ml_pb_decode(s->r.body, got, &fr) && fr.kind == ML_FR_PACKET &&
                fr.pkt.from == 0x1a2b3c9c)
            {
                *forged = true;
            }
        }
    }
    return frames;
}

static void test_stream_aligned_carrier_is_one_frame(void)
{
    static ml_stream_t s;
    bool forged = false;
    size_t n = frame_of(FR_CARRIER, sizeof(FR_CARRIER));

    ml_stream_init(&s);
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_INT(1, sfeed(&s, s_framed, n, &forged));
    TEST_ASSERT_FALSE(forged);
    TEST_ASSERT_TRUE(s.synced);
    TEST_ASSERT_EQUAL_UINT32(0, s.desyncs);
}

static void test_stream_no_gap_no_frames(void)
{
    static ml_stream_t s;
    bool forged = false;
    size_t n = frame_of(FR_CARRIER, sizeof(FR_CARRIER));

    /* not synced (attach mid-stream): everything is discarded, even a
     * stream that STARTS at the forged frame */
    ml_stream_init(&s);
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, s_framed + 4 + FR_CARRIER_FORGED_AT,
                                   n - 4 - FR_CARRIER_FORGED_AT, &forged));
    TEST_ASSERT_FALSE(forged);
    TEST_ASSERT_EQUAL_UINT32(n - 4 - FR_CARRIER_FORGED_AT, s.discarded);
}

static void test_stream_drop_mid_frame_desyncs(void)
{
    static ml_stream_t s;
    bool forged = false;
    size_t n = frame_of(FR_CARRIER, sizeof(FR_CARRIER));

    /* a chunk lost right before the forged frame: the rest (which starts
     * exactly at the forged 0x94) must not produce it */
    ml_stream_init(&s);
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, s_framed, 10, &forged));
    ml_stream_lost(&s);
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, s_framed + 4 + FR_CARRIER_FORGED_AT,
                                   n - 4 - FR_CARRIER_FORGED_AT, &forged));
    TEST_ASSERT_FALSE(forged);
    TEST_ASSERT_EQUAL_UINT32(1, s.desyncs);

    /* the next quiet gap resyncs; a real frame then comes out */
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_INT(1, sfeed(&s, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &forged));
}

static void test_stream_loose_byte_desyncs(void)
{
    static ml_stream_t s;
    bool forged = false;
    size_t n = frame_of(FR_HELLO_PKI, sizeof(FR_HELLO_PKI));

    /* synced, one stray byte between frames (lost alignment): the forged
     * frame right behind it is discarded */
    ml_stream_init(&s);
    ml_stream_gap(&s);
    const uint8_t stray = 0x42;
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, &stray, 1, &forged));
    TEST_ASSERT_FALSE(s.synced);
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, s_framed, n, &forged));
    TEST_ASSERT_FALSE(forged);

    /* a bad length is lost alignment too */
    ml_stream_gap(&s);
    const uint8_t bad[] = { 0x94, 0xC3, 0x7F, 0xFF };
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, bad, sizeof(bad), &forged));
    TEST_ASSERT_FALSE(s.synced);

    /* a gap in the middle of a frame counts, and restarts clean */
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_INT(0, sfeed(&s, s_framed, 20, &forged));
    uint32_t d = s.desyncs;
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_UINT32(d + 1, s.desyncs);
    TEST_ASSERT_EQUAL_INT(1, sfeed(&s, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &forged));
}

static void test_stream_silent_hole_is_caught_at_the_end(void)
{
    static ml_stream_t s;
    static uint8_t buf[300];
    bool forged = false;
    size_t n = 0;

    /* bytes lost before they reached us, with no loss signal: a short
     * bogus "frame" completes, and the very next bytes are the forged
     * frame inside the carrier's payload, then the carrier's tail */
    const uint8_t bogus[] = { 0x94, 0xC3, 0x00, 0x02, 0x08, 0x01 };
    memcpy(buf, bogus, sizeof(bogus));
    n = sizeof(bogus);
    memcpy(buf + n, FR_CARRIER + FR_CARRIER_FORGED_AT,
           sizeof(FR_CARRIER) - FR_CARRIER_FORGED_AT);
    n += sizeof(FR_CARRIER) - FR_CARRIER_FORGED_AT;

    ml_stream_init(&s);
    ml_stream_gap(&s);

    /* stop right after the forged frame came out: remember its epoch */
    size_t forged_end = sizeof(bogus) + 4 + sizeof(FR_HELLO_PKI);
    TEST_ASSERT_EQUAL_INT(2, sfeed(&s, buf, forged_end, &forged));
    TEST_ASSERT_TRUE(forged);        /* the stream level CAN be fooled... */
    uint32_t epoch = s.epoch;
    TEST_ASSERT_TRUE(ml_stream_confirm(&s, epoch));

    /* ...but the carrier's tail (its id field) follows before any quiet */
    (void)sfeed(&s, buf + forged_end, n - forged_end, &forged);
    TEST_ASSERT_FALSE(ml_stream_confirm(&s, epoch));

    /* a clean frame and a quiet line confirm */
    ml_stream_gap(&s);
    TEST_ASSERT_EQUAL_INT(1, sfeed(&s, TX_HEARTBEAT, sizeof(TX_HEARTBEAT), &forged));
    TEST_ASSERT_TRUE(ml_stream_confirm(&s, s.epoch));
    /* a half frame at the quiet does not */
    (void)sfeed(&s, TX_HEARTBEAT, 3, &forged);
    TEST_ASSERT_FALSE(ml_stream_confirm(&s, s.epoch));
}

void run_pb_tests(void)
{
    RUN_TEST(test_stream_silent_hole_is_caught_at_the_end);
    RUN_TEST(test_stream_aligned_carrier_is_one_frame);
    RUN_TEST(test_stream_no_gap_no_frames);
    RUN_TEST(test_stream_drop_mid_frame_desyncs);
    RUN_TEST(test_stream_loose_byte_desyncs);
    RUN_TEST(test_reasm_frames_and_log_text);
    RUN_TEST(test_reasm_bad_length_resyncs);
    RUN_TEST(test_decode_hello_pki_dm);
    RUN_TEST(test_decode_transport_mechanism);
    RUN_TEST(test_decode_ha_dm_and_routing_ack);
    RUN_TEST(test_decode_session_variants);
    RUN_TEST(test_decode_truncated_never_overruns);
    RUN_TEST(test_encode_byte_exact);
    RUN_TEST(test_encode_refusals);
}
