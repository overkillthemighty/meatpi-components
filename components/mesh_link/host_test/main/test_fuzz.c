/**
 * @file test_fuzz.c
 * @brief Decoder fuzz (2026-12-10): every real frame we have, truncated at
 *        every length and mutated (bit flips, random bytes, rewritten tags,
 *        random lengths and varints), fed to every pure decoder. Pass = no
 *        crash (run under AddressSanitizer / UBSan when the host test enables
 *        them), and any payload pointer stays inside the input.
 *        Deterministic: a fixed-seed xorshift, no libc rand().
 */
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "mesh_link_nodecfg.h"
#include "mesh_link_pb.h"
#include "test_nodecfg_vectors.h"
#include "test_vectors.h"

typedef struct
{
    const uint8_t *p;
    size_t         n;
} seed_t;

#define SEED(v) { (v), sizeof(v) }

static const seed_t SEEDS[] =
{
    SEED(FR_MY_INFO), SEED(FR_CONFIG_COMPLETE), SEED(FR_UNKNOWN_VARIANT),
    SEED(FR_HELLO_PKI), SEED(FR_HA_DM_PKI), SEED(FR_ROUTING_ACK),
    SEED(FR_QUEUE_STATUS), SEED(FR_BROADCAST), SEED(FR_REBOOTED),
    SEED(FR_CARRIER),
    SEED(FR_CFG_ROUTER), SEED(FR_CFG_MUTE), SEED(FR_CFG_REBC_NONE),
    SEED(FR_CFG_REBC_CORE), SEED(FR_CFG_POWER), SEED(FR_CFG_WIFI),
    SEED(FR_CFG_BT_NOPIN), SEED(FR_CFG_BT_PIN), SEED(FR_CFG_BT_OFF),
    SEED(FR_CFG_SEC), SEED(FR_CFG_SEC_OFF), SEED(FR_MOD_MQTT),
    SEED(FR_MOD_SF_SERVER), SEED(FR_MOD_SF_CLIENT), SEED(FR_META),
    SEED(FR_META_LONG),
    /* the ToRadio frames too: framed, and a different wire shape */
    SEED(TX_WANT_CONFIG), SEED(TX_HEARTBEAT), SEED(TX_TEXT_ACK),
    SEED(TX_TEXT_BCAST_CH2_200),
};

#define N_SEEDS (sizeof(SEEDS) / sizeof(SEEDS[0]))
#define MUTATIONS 400

static uint32_t s_rng = 0x2545F491u;

static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

static ml_stream_t s_stream;
static ml_nodecfg_t s_cfg;
static uint32_t s_runs;
static uint32_t s_frames_out;

/* one input through every decoder; `buf` is an exact-size heap copy so a
 * read past the end is an AddressSanitizer report, not silent */
static void run_all(const uint8_t *src, size_t n)
{
    uint8_t *buf = malloc(n ? n : 1);
    ml_fromradio_t fr;
    uint32_t err;

    TEST_ASSERT_NOT_NULL(buf);
    if (n)
    {
        memcpy(buf, src, n);
    }
    s_runs++;

    if (ml_pb_decode(buf, n, &fr) && fr.kind == ML_FR_PACKET && fr.pkt.decoded &&
        fr.pkt.payload_len > 0)
    {
        TEST_ASSERT_TRUE(fr.pkt.payload >= buf);
        TEST_ASSERT_TRUE(fr.pkt.payload + fr.pkt.payload_len <= buf + n);
    }
    TEST_ASSERT_TRUE(fr.pkt.pubkey_len <= 32);

    (void)ml_pb_routing_error(buf, n, &err);

    ml_nodecfg_init(&s_cfg);
    (void)ml_nodecfg_feed(&s_cfg, buf, n);
    TEST_ASSERT_TRUE(strlen(s_cfg.fw) <= ML_NC_FW_MAX);
    (void)ml_nodecfg_warnings(&s_cfg);

    /* the byte stream: the input raw, then the input as a frame body */
    ml_stream_init(&s_stream);
    ml_stream_gap(&s_stream);
    for (size_t i = 0; i < n; i++)
    {
        size_t got = ml_stream_byte(&s_stream, buf[i]);
        if (got > 0)
        {
            TEST_ASSERT_TRUE(got <= ML_FRAME_MAX);
            s_frames_out++;
            (void)ml_pb_decode(s_stream.r.body, got, &fr);
        }
    }
    if (n <= ML_FRAME_MAX)
    {
        ml_stream_gap(&s_stream);
        const uint8_t head[4] = { 0x94, 0xC3, (uint8_t)(n >> 8), (uint8_t)n };
        size_t got = 0;
        for (size_t i = 0; i < sizeof(head); i++)
        {
            got = ml_stream_byte(&s_stream, head[i]);
        }
        for (size_t i = 0; i < n; i++)
        {
            got = ml_stream_byte(&s_stream, buf[i]);
        }
        if (n > 0)
        {
            TEST_ASSERT_EQUAL_UINT(n, got);      /* a clean frame comes out whole */
            s_frames_out++;
        }
    }
    free(buf);
}

static void mutate(const seed_t *s, uint8_t *work, size_t *n)
{
    memcpy(work, s->p, s->n);
    *n = s->n;
    size_t at = rnd() % *n;

    switch (rnd() % 6)
    {
        case 0:                                  /* flip 1..3 bits */
            for (uint32_t k = 1 + rnd() % 3; k > 0; k--)
            {
                work[rnd() % *n] ^= (uint8_t)(1u << (rnd() % 8));
            }
            break;
        case 1:                                  /* a random byte */
            work[at] = (uint8_t)rnd();
            break;
        case 2:                                  /* a rewritten tag (field, wire type) */
            work[at] = (uint8_t)(((rnd() % 20) << 3) | (rnd() % 8));
            break;
        case 3:                                  /* a random (large) length */
            work[at] = (uint8_t)(0x80 | (rnd() % 0x80));
            break;
        case 4:                                  /* a run of continuation bytes */
            for (size_t k = at; k < *n && k < at + 12; k++)
            {
                work[k] = 0xFF;
            }
            break;
        default:                                 /* cut anywhere, then noise */
            *n = at;                             /* work[] is larger than any seed */
            work[(*n)++] = (uint8_t)rnd();
            break;
    }
}

static void test_decoders_survive_truncation_and_mutation(void)
{
    static uint8_t work[600];

    s_runs = 0;
    s_frames_out = 0;
    for (size_t i = 0; i < N_SEEDS; i++)
    {
        const seed_t *s = &SEEDS[i];

        run_all(s->p, s->n);                         /* intact */
        for (size_t cut = 0; cut <= s->n; cut++)     /* every truncation */
        {
            run_all(s->p, cut);
        }
        for (int m = 0; m < MUTATIONS; m++)
        {
            size_t n;
            mutate(s, work, &n);
            run_all(work, n);
        }
    }
    TEST_ASSERT_TRUE(s_runs > 10000);
    TEST_ASSERT_TRUE(s_frames_out > 0);
}

static void test_decoders_survive_random_garbage(void)
{
    static uint8_t junk[ML_FRAME_MAX];

    for (int round = 0; round < 300; round++)
    {
        size_t n = rnd() % sizeof(junk);

        for (size_t i = 0; i < n; i++)
        {
            junk[i] = (uint8_t)rnd();
        }
        run_all(junk, n);
    }
}

/* ml_pb_routing_error on mutated Routing PAYLOADS (not only whole frames):
 * an ACK, NAKs (NO_CHANNEL, the PKI refusals), the car's ACK with a newer
 * field 4, and a repeated / out-of-order shape */
static const uint8_t R_ACK[] = { 0x18, 0x00 };
static const uint8_t R_NO_CHANNEL[] = { 0x18, 0x06 };
static const uint8_t R_PKI_FAILED[] = { 0x18, 0x22 };
static const uint8_t R_PKI_UNKNOWN[] = { 0x18, 0x23 };
static const uint8_t R_PKI_SEND_FAIL[] = { 0x18, 0x27 };
static const uint8_t R_CAR_ACK[] = { 0x18, 0x00, 0x22, 0x08, 0x16, 0xac, 0x4f,
                                     0x4e, 0x16, 0xb9, 0xe5, 0x97 };
static const uint8_t R_TWICE[] = { 0x18, 0x22, 0x08, 0x01, 0x18, 0x06 };

static const seed_t ROUTING_SEEDS[] =
{
    SEED(R_ACK), SEED(R_NO_CHANNEL), SEED(R_PKI_FAILED), SEED(R_PKI_UNKNOWN),
    SEED(R_PKI_SEND_FAIL), SEED(R_CAR_ACK), SEED(R_TWICE),
};

static void test_routing_error_survives_mutation(void)
{
    static uint8_t work[600];

    for (size_t i = 0; i < sizeof(ROUTING_SEEDS) / sizeof(ROUTING_SEEDS[0]); i++)
    {
        const seed_t *s = &ROUTING_SEEDS[i];

        for (size_t cut = 0; cut <= s->n; cut++)
        {
            uint8_t *b = malloc(cut ? cut : 1);
            uint32_t e = 0;

            TEST_ASSERT_NOT_NULL(b);
            memcpy(b, s->p, cut);
            (void)ml_pb_routing_error(b, cut, &e);
            free(b);
        }
        for (int m = 0; m < 2000; m++)
        {
            size_t n;
            uint32_t e = 0;

            mutate(s, work, &n);

            uint8_t *b = malloc(n ? n : 1);
            TEST_ASSERT_NOT_NULL(b);
            memcpy(b, work, n);
            bool ok = ml_pb_routing_error(b, n, &e);
            if (!ok)
            {
                TEST_ASSERT_TRUE(n > 0);     /* only a non-empty one is malformed */
            }
            free(b);
        }
    }
}

void run_fuzz_tests(void)
{
    RUN_TEST(test_routing_error_survives_mutation);
    RUN_TEST(test_decoders_survive_truncation_and_mutation);
    RUN_TEST(test_decoders_survive_random_garbage);
}
