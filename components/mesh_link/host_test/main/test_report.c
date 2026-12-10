/**
 * @file test_report.c
 * @brief mesh_link_report: the telemetry frame, byte-exact against the
 *        Python reference codec (tools/wican_mesh_frame.py) and, framed on port
 *        256, against the official protobuf serializer.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "mesh_link_pb.h"
#include "mesh_link_report.h"
#include "test_report_vectors.h"

typedef struct
{
    const char *name;
    double      v;
    uint32_t    age_s;
} reading_t;

/* the same readings the reference encoded (values, ages) */
static const reading_t READINGS[] =
{
    { "SW_SOC", 100.0008, 0 },
    { "FUEL", 62.5, 3600 },
    { "SW_RANGE_KM", 35.40625, 0 },
    { "HV_V", 391.04, 0 },
    { "HV_A", -12.35, 0 },
    { "HV_HEALTH", 72.0, 0 },
    { "battery.voltage", 12.605, 0 },
    { "SW_CORD", 1.0, 0 },
    { "SW_CHGRSTAT", 4.0, 0 },
    { "AC_C_V", 240.0, 0 },
    { "AC_C_C", 5.4, 0 },
    { "BATT_TEMP", -7.5, 0 },
    { "TIRE_LF", 35.9724, 999999 },
    { "TIRE_RR", 38.2932, 0 },
    { "SPEED", 99999.0, 0 },             /* clamps to int16 */
    { "ODOMETER", 81234.0, UINT32_MAX }, /* unknown age */
};

static bool get(const char *name, double *v, uint32_t *age_s, void *ctx)
{
    (void)ctx;
    for (size_t i = 0; i < sizeof(READINGS) / sizeof(READINGS[0]); i++)
    {
        if (strcmp(READINGS[i].name, name) == 0)
        {
            *v = READINGS[i].v;
            *age_s = READINGS[i].age_s;
            return true;
        }
    }
    return false;                        /* no reading: left out */
}

static ml_rep_dict_t s_d;
static char s_err[96];

static void test_report_spec_and_hash(void)
{
    TEST_ASSERT_TRUE(ml_rep_parse(REP_SPEC, 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_EQUAL_UINT8(29, s_d.n);
    TEST_ASSERT_EQUAL_HEX16(REP_HASH, s_d.hash);
    TEST_ASSERT_EQUAL_STRING("battery.voltage", s_d.f[7].name);
    TEST_ASSERT_EQUAL_UINT8(4, s_d.f[28].size);
    TEST_ASSERT_EQUAL_UINT8(2, s_d.f[0].size);

    /* spaces do not change the hash */
    static ml_rep_dict_t d2;
    TEST_ASSERT_TRUE(ml_rep_parse("SW_SOC/0.1, FUEL/0.5", 210, &d2, s_err,
                                  sizeof(s_err)));
    static ml_rep_dict_t d3;
    TEST_ASSERT_TRUE(ml_rep_parse("SW_SOC/0.1,FUEL/0.5", 210, &d3, s_err,
                                  sizeof(s_err)));
    TEST_ASSERT_EQUAL_HEX16(d3.hash, d2.hash);
}

static void test_report_frame_byte_exact(void)
{
    uint8_t out[256];

    TEST_ASSERT_TRUE(ml_rep_parse(REP_SPEC, 210, &s_d, s_err, sizeof(s_err)));
    size_t n = ml_rep_build(&s_d, REP_SEQ, REP_EPOCH, 1, get, NULL, out,
                            sizeof(out));
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_FRAME), n);
    TEST_ASSERT_EQUAL_MEMORY(REP_FRAME, out, sizeof(REP_FRAME));

    /* too small a buffer: nothing half-built */
    TEST_ASSERT_EQUAL_UINT(0, ml_rep_build(&s_d, 0, 0, 0, get, NULL, out, 20));
    TEST_ASSERT_EQUAL_UINT(0, ml_rep_build(&s_d, 0, 0, 0, get, NULL, out, 5));
}

static void test_report_on_port_256_byte_exact(void)
{
    uint8_t out[300];

    size_t n = ml_pb_frame_data(0x3e4f5038, 0x0A0B0C0D, 0, true, ML_PORT_PRIVATE,
                                REP_FRAME, sizeof(REP_FRAME), out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO), n);
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO, out, sizeof(REP_TORADIO));
}

static void test_report_spec_refusals(void)
{
    TEST_ASSERT_FALSE(ml_rep_parse("SW_SOC", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_FALSE(ml_rep_parse("/0.1", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_FALSE(ml_rep_parse("A/0", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_FALSE(ml_rep_parse("A/-1", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_FALSE(ml_rep_parse("A/x", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_FALSE(ml_rep_parse("A/1/3", 210, &s_d, s_err, sizeof(s_err)));

    /* 41 fields */
    static char many[41 * 6 + 1];
    size_t at = 0;
    for (int i = 0; i < 41; i++)
    {
        at += (size_t)snprintf(many + at, sizeof(many) - at, "%sA%d/1",
                               i ? "," : "", i % 10);
    }
    TEST_ASSERT_FALSE(ml_rep_parse(many, 1000, &s_d, s_err, sizeof(s_err)));

    /* more than one packet can hold: 29 fields need 11 + 28*4 + 6 = 129 */
    TEST_ASSERT_FALSE(ml_rep_parse(REP_SPEC, 128, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_TRUE(ml_rep_parse(REP_SPEC, 129, &s_d, s_err, sizeof(s_err)));

    /* empty = a header-only report */
    TEST_ASSERT_TRUE(ml_rep_parse("", 210, &s_d, s_err, sizeof(s_err)));
    TEST_ASSERT_EQUAL_UINT8(0, s_d.n);
}

void run_report_tests(void)
{
    RUN_TEST(test_report_spec_and_hash);
    RUN_TEST(test_report_frame_byte_exact);
    RUN_TEST(test_report_on_port_256_byte_exact);
    RUN_TEST(test_report_spec_refusals);
}

static void test_report_hop_limit_7_byte_exact(void)
{
    uint8_t out[300];
    ml_tx_t tx =
    {
        .to = 0x3e4f5038, .id = 0x0A0B0C0D, .channel = 0, .want_ack = true,
        .hop_limit = 7, .portnum = ML_PORT_PRIVATE, .payload = REP_FRAME,
        .len = sizeof(REP_FRAME),
    };

    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO_HOP7), ml_pb_frame_packet(&tx, out,
                                                                        sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO_HOP7, out, sizeof(REP_TORADIO_HOP7));

    tx.hop_limit = 8;                        /* Meshtastic's maximum is 7 */
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_packet(&tx, out, sizeof(out)));
    tx.hop_limit = 0;                        /* 0 = the node's default: no field */
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO), ml_pb_frame_packet(&tx, out,
                                                                   sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO, out, sizeof(REP_TORADIO));
}

static void test_routing_error_from_real_payloads(void)
{
    /* captured 2026-12-09: "GAA=" (ack), "GAY=" (NO_CHANNEL), the car's
     * ACK with a newer field 4 the decoder must skip */
    const uint8_t ack[] = { 0x18, 0x00 };
    const uint8_t no_channel[] = { 0x18, 0x06 };
    const uint8_t car_ack[] = { 0x18, 0x00, 0x22, 0x08, 0x16, 0xac, 0x4f, 0x4e,
                                0x16, 0xb9, 0xe5, 0x97 };
    const uint8_t max_retx[] = { 0x18, 0x05 };
    const uint8_t bad[] = { 0x18 };
    uint32_t e = 99;

    TEST_ASSERT_TRUE(ml_pb_routing_error(ack, sizeof(ack), &e));
    TEST_ASSERT_EQUAL_UINT32(0, e);
    TEST_ASSERT_TRUE(ml_pb_routing_error(no_channel, sizeof(no_channel), &e));
    TEST_ASSERT_EQUAL_UINT32(6, e);
    TEST_ASSERT_TRUE(ml_pb_routing_error(car_ack, sizeof(car_ack), &e));
    TEST_ASSERT_EQUAL_UINT32(0, e);
    TEST_ASSERT_TRUE(ml_pb_routing_error(max_retx, sizeof(max_retx), &e));
    TEST_ASSERT_EQUAL_UINT32(5, e);
    TEST_ASSERT_TRUE(ml_pb_routing_error(NULL, 0, &e));   /* empty = ACK */
    TEST_ASSERT_EQUAL_UINT32(0, e);
    TEST_ASSERT_FALSE(ml_pb_routing_error(bad, sizeof(bad), &e));
}

/* PKI-only (2026-12-10): public_key (16) and pki_encrypted (17) after the
 * existing fields, byte-exact against the official serializer */
static void test_report_pki_byte_exact(void)
{
    static const uint8_t HA_KEY[32] =
    {
        0x40, 0x41, 0x42, 0x43, 0x44, 0x45, 0x46, 0x47, 0x48, 0x49, 0x4a, 0x4b,
        0x4c, 0x4d, 0x4e, 0x4f, 0x50, 0x51, 0x52, 0x53, 0x54, 0x55, 0x56, 0x57,
        0x58, 0x59, 0x5a, 0x5b, 0x5c, 0x5d, 0x5e, 0x5f,
    };
    uint8_t out[300];
    ml_tx_t tx =
    {
        .to = 0x3e4f5038, .id = 0x0A0B0C0D, .channel = 0, .want_ack = true,
        .hop_limit = 7, .portnum = ML_PORT_PRIVATE, .payload = REP_FRAME,
        .len = sizeof(REP_FRAME), .pki = true, .pubkey = HA_KEY,
    };

    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO_PKI), ml_pb_frame_packet(&tx, out,
                                                                       sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO_PKI, out, sizeof(REP_TORADIO_PKI));

    /* pki off, no key: the old frame, byte for byte */
    tx.pki = false;
    tx.pubkey = NULL;
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO_HOP7), ml_pb_frame_packet(&tx, out,
                                                                        sizeof(out)));
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO_HOP7, out, sizeof(REP_TORADIO_HOP7));

    /* pki without a key: the old frame + field 17 (88 01 01), lengths +3 */
    tx.pki = true;
    size_t n = ml_pb_frame_packet(&tx, out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO_HOP7) + 3, n);
    TEST_ASSERT_EQUAL_HEX8(sizeof(REP_TORADIO_HOP7) - 4 + 3, out[3]);
    TEST_ASSERT_EQUAL_HEX8(REP_TORADIO_HOP7[5] + 3, out[5]);
    TEST_ASSERT_EQUAL_MEMORY(REP_TORADIO_HOP7 + 6, out + 6,
                             sizeof(REP_TORADIO_HOP7) - 6);
    TEST_ASSERT_EQUAL_HEX8(0x88, out[n - 3]);
    TEST_ASSERT_EQUAL_HEX8(0x01, out[n - 2]);
    TEST_ASSERT_EQUAL_HEX8(0x01, out[n - 1]);

    /* a key without pki: the old frame + field 16 (82 01 20 + 32 bytes); the
     * packet length passes 127, so its own varint grows by one byte */
    tx.pki = false;
    tx.pubkey = HA_KEY;
    n = ml_pb_frame_packet(&tx, out, sizeof(out));
    TEST_ASSERT_EQUAL_UINT(sizeof(REP_TORADIO_HOP7) + 36, n);
    TEST_ASSERT_EQUAL_MEMORY(HA_KEY, out + n - 32, 32);

    /* no room: nothing half-written */
    tx.pki = true;
    TEST_ASSERT_EQUAL_UINT(0, ml_pb_frame_packet(&tx, out,
                                                 sizeof(REP_TORADIO_PKI) - 1));
}

void run_report_tests_2(void)
{
    RUN_TEST(test_report_pki_byte_exact);
    RUN_TEST(test_report_hop_limit_7_byte_exact);
    RUN_TEST(test_routing_error_from_real_payloads);
}
