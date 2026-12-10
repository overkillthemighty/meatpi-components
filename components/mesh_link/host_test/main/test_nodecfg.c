/**
 * @file test_nodecfg.c
 * @brief mesh_link_nodecfg: the node's configuration out of real handshake
 *        frames (official protobuf serializer), and the warning words
 *        (2026-12-10).
 */
#include <string.h>

#include "unity.h"

#include "mesh_link_nodecfg.h"
#include "test_nodecfg_vectors.h"

#define FEED(c, v) ml_nodecfg_feed(&(c), (v), sizeof(v))

static ml_nodecfg_t s_c;

static void test_quiet_node_has_no_warnings(void)
{
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));   /* nothing seen */

    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_ROUTER));
    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_BT_OFF));
    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_SEC_OFF));
    TEST_ASSERT_TRUE(FEED(s_c, FR_MOD_SF_CLIENT));
    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_REBC_CORE));
    TEST_ASSERT_EQUAL_UINT8(ML_NC_DEVICE | ML_NC_BLUETOOTH | ML_NC_SECURITY |
                            ML_NC_SF, s_c.seen);
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));
    TEST_ASSERT_FALSE(s_c.bt_enabled);       /* an empty section = false */
    TEST_ASSERT_EQUAL_UINT8(0, s_c.n_admin_keys);
    TEST_ASSERT_EQUAL_UINT8(5, s_c.rebroadcast_mode);   /* CORE_PORTNUMS_ONLY */
}

static void test_each_section_decodes(void)
{
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_ROUTER));
    TEST_ASSERT_EQUAL_UINT8(2, s_c.role);

    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_POWER));
    TEST_ASSERT_TRUE(s_c.is_power_saving);

    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_WIFI));       /* + an unknown string field */
    TEST_ASSERT_TRUE(s_c.wifi_enabled);

    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_BT_NOPIN));
    TEST_ASSERT_TRUE(s_c.bt_enabled);
    TEST_ASSERT_EQUAL_UINT8(ML_BT_NO_PIN, s_c.bt_mode);

    TEST_ASSERT_TRUE(FEED(s_c, FR_CFG_SEC));
    TEST_ASSERT_EQUAL_UINT8(2, s_c.n_admin_keys);
    TEST_ASSERT_TRUE(s_c.admin_channel_enabled);

    TEST_ASSERT_TRUE(FEED(s_c, FR_MOD_MQTT));
    TEST_ASSERT_TRUE(s_c.mqtt_enabled);

    TEST_ASSERT_TRUE(FEED(s_c, FR_MOD_SF_SERVER));
    TEST_ASSERT_TRUE(s_c.sf_enabled);
    TEST_ASSERT_TRUE(s_c.sf_server);

    TEST_ASSERT_TRUE(FEED(s_c, FR_META));
    TEST_ASSERT_EQUAL_STRING("2.8.1.abc1234", s_c.fw);
    TEST_ASSERT_EQUAL_UINT8(0xFF, s_c.seen);
}

static void test_all_warnings_and_their_words(void)
{
    char list[160];

    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_MUTE);
    (void)FEED(s_c, FR_CFG_POWER);
    (void)FEED(s_c, FR_CFG_WIFI);
    (void)FEED(s_c, FR_CFG_BT_NOPIN);
    (void)FEED(s_c, FR_CFG_SEC);
    (void)FEED(s_c, FR_MOD_MQTT);
    (void)FEED(s_c, FR_MOD_SF_SERVER);

    uint16_t m = ml_nodecfg_warnings(&s_c);
    TEST_ASSERT_EQUAL_HEX16(0xFF, m);
    TEST_ASSERT_EQUAL_UINT(8, ml_nodecfg_list(m, list, sizeof(list)));
    TEST_ASSERT_EQUAL_STRING("bluetooth_on,bluetooth_no_pin,store_forward_server,"
                             "admin_channel,mqtt_on,wifi_on,power_saving,"
                             "no_rebroadcast", list);
    TEST_ASSERT_EQUAL_STRING("bluetooth_on", ml_nodecfg_word(0));
    TEST_ASSERT_EQUAL_STRING("no_rebroadcast", ml_nodecfg_word(7));
    TEST_ASSERT_NULL(ml_nodecfg_word(8));
}

static void test_single_warnings(void)
{
    char list[160];

    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_BT_PIN);          /* bluetooth on, with a PIN */
    TEST_ASSERT_EQUAL_HEX16(ML_NW_BLUETOOTH_ON, ml_nodecfg_warnings(&s_c));
    TEST_ASSERT_EQUAL_UINT(1, ml_nodecfg_list(ML_NW_BLUETOOTH_ON, list,
                                              sizeof(list)));
    TEST_ASSERT_EQUAL_STRING("bluetooth_on", list);

    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_MOD_SF_CLIENT);       /* S&F on but not a server */
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));

    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_REBC_NONE);       /* rebroadcast NONE, role CLIENT */
    TEST_ASSERT_EQUAL_HEX16(ML_NW_NO_REBROADCAST, ml_nodecfg_warnings(&s_c));

    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_MUTE);            /* role CLIENT_MUTE */
    TEST_ASSERT_EQUAL_HEX16(ML_NW_NO_REBROADCAST, ml_nodecfg_warnings(&s_c));

    /* an empty mask is an empty string, and a tiny buffer is still safe */
    TEST_ASSERT_EQUAL_UINT(0, ml_nodecfg_list(0, list, sizeof(list)));
    TEST_ASSERT_EQUAL_STRING("", list);
    char tiny[16];     /* a word that does not fit whole is left out */
    TEST_ASSERT_EQUAL_UINT(8, ml_nodecfg_list(0xFF, tiny, sizeof(tiny)));
    TEST_ASSERT_EQUAL_STRING("bluetooth_on", tiny);
    TEST_ASSERT_EQUAL_UINT(8, ml_nodecfg_list(0xFF, tiny, 8));
    TEST_ASSERT_EQUAL_STRING("", tiny);
    TEST_ASSERT_EQUAL_UINT(0, ml_nodecfg_list(0xFF, tiny, 0));
}

static void test_a_section_never_received_is_never_warned(void)
{
    /* the bluetooth section alone must not make anything else warn, and a
     * node that only sent a device section says nothing about wifi / mqtt */
    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_ROUTER);
    TEST_ASSERT_EQUAL_UINT8(ML_NC_DEVICE, s_c.seen);
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));
    TEST_ASSERT_EQUAL_STRING("", s_c.fw);

    /* fields set by hand without the seen bit are ignored */
    s_c.mqtt_enabled = true;
    s_c.sf_enabled = true;
    s_c.sf_server = true;
    s_c.wifi_enabled = true;
    s_c.bt_enabled = true;
    s_c.admin_channel_enabled = true;
    s_c.is_power_saving = true;
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));
}

static void test_firmware_version_cap_and_charset(void)
{
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_TRUE(FEED(s_c, FR_META_LONG));
    TEST_ASSERT_EQUAL_UINT(ML_NC_FW_MAX, strlen(s_c.fw));
    TEST_ASSERT_EQUAL_STRING("2.8.1.0123456789abcdef01", s_c.fw);

    /* control bytes become '?': the string goes into JSON */
    const uint8_t meta[] = { 0x6a, 0x05, 0x0a, 0x03, 'a', 0x01, 'b' };
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_TRUE(ml_nodecfg_feed(&s_c, meta, sizeof(meta)));
    TEST_ASSERT_EQUAL_STRING("a?b", s_c.fw);
}

static void test_unknown_variants_and_fields_are_skipped(void)
{
    /* FromRadio field 19 (a variant newer than the protobufs), a packet
     * (2) and my_info (3): not ours, not an error, nothing changes */
    const uint8_t other[] = { 0x9a, 0x01, 0x02, 0x08, 0x01,
                              0x12, 0x02, 0x08, 0x01, 0x1a, 0x02, 0x08, 0x01 };
    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_POWER);
    ml_nodecfg_t before = s_c;
    TEST_ASSERT_TRUE(FEED(s_c, other));
    TEST_ASSERT_EQUAL_MEMORY(&before, &s_c, sizeof(s_c));

    /* an unknown Config variant (field 99) beside a known one: skipped by tag */
    const uint8_t cfg[] = { 0x2a, 0x07, 0x9a, 0x06, 0x02, 0x08, 0x01,    /* 99 */
                            0x1a, 0x00 };                                /* 3: {} */
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_TRUE(FEED(s_c, cfg));
    TEST_ASSERT_EQUAL_UINT8(ML_NC_POWER, s_c.seen);
}

static void test_malformed_frames_are_refused_and_not_kept(void)
{
    /* every truncation of a frame: never an overrun (asan, fuzz), and a
     * variant that did not parse completely commits nothing */
    ml_nodecfg_init(&s_c);
    for (size_t n = 0; n < sizeof(FR_CFG_SEC); n++)
    {
        ml_nodecfg_t c;
        ml_nodecfg_init(&c);
        bool ok = ml_nodecfg_feed(&c, FR_CFG_SEC, n);
        if (!ok)
        {
            TEST_ASSERT_EQUAL_UINT8(0, c.seen);
            TEST_ASSERT_FALSE(c.admin_channel_enabled);
        }
    }

    /* power.is_power_saving sent as a fixed32: not the field we know, skipped */
    const uint8_t wt[] = { 0x2a, 0x07, 0x1a, 0x05, 0x0d, 0x01, 0x00, 0x00, 0x00 };
    ml_nodecfg_init(&s_c);
    TEST_ASSERT_TRUE(ml_nodecfg_feed(&s_c, wt, sizeof(wt)));
    TEST_ASSERT_EQUAL_UINT8(ML_NC_POWER, s_c.seen);
    TEST_ASSERT_FALSE(s_c.is_power_saving);

    const uint8_t group[] = { 0x2b };                                /* wt 3 */
    TEST_ASSERT_FALSE(ml_nodecfg_feed(&s_c, group, sizeof(group)));
    const uint8_t field0[] = { 0x00, 0x01 };
    TEST_ASSERT_FALSE(ml_nodecfg_feed(&s_c, field0, sizeof(field0)));
    TEST_ASSERT_FALSE(ml_nodecfg_feed(&s_c, NULL, 4));
    TEST_ASSERT_TRUE(ml_nodecfg_feed(&s_c, NULL, 0));
}

static void test_a_later_section_replaces_an_earlier_one(void)
{
    ml_nodecfg_init(&s_c);
    (void)FEED(s_c, FR_CFG_BT_NOPIN);
    TEST_ASSERT_TRUE(s_c.bt_enabled);
    (void)FEED(s_c, FR_CFG_BT_OFF);          /* the next handshake: bt off */
    TEST_ASSERT_FALSE(s_c.bt_enabled);
    TEST_ASSERT_EQUAL_UINT8(0, s_c.bt_mode);
    TEST_ASSERT_EQUAL_HEX16(0, ml_nodecfg_warnings(&s_c));
}

void run_nodecfg_tests(void)
{
    RUN_TEST(test_quiet_node_has_no_warnings);
    RUN_TEST(test_each_section_decodes);
    RUN_TEST(test_all_warnings_and_their_words);
    RUN_TEST(test_single_warnings);
    RUN_TEST(test_a_section_never_received_is_never_warned);
    RUN_TEST(test_firmware_version_cap_and_charset);
    RUN_TEST(test_unknown_variants_and_fields_are_skipped);
    RUN_TEST(test_malformed_frames_are_refused_and_not_kept);
    RUN_TEST(test_a_later_section_replaces_an_earlier_one);
}
