/**
 * @file test_auth.c
 * @brief mesh_link_auth: every branch of the command gate.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "mesh_link_auth.h"

#define ME      0x2c3d4e5fu
#define USER    0x1a2b3c9cu
#define HA      0x3e4f5038u
#define NOW     1796871730LL

static ml_auth_cfg_t s_cfg;
static ml_auth_state_t s_st;
static ml_packet_t s_pkt;
static ml_cmd_t s_cmd;
static char s_text[ML_TEXT_MAX + 1];

static const uint8_t KEY_J[32] = { 0x5e, 0x1f, 0x2a, 0x7c, 1, 2, 3, 4 };
static const uint8_t KEY_X[32] = { 0x11, 0x22 };

static void setup(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    strcpy(s_cfg.allow[0].name, "user");
    s_cfg.allow[0].node = USER;
    memcpy(s_cfg.allow[0].key, KEY_J, 32);
    s_cfg.allow[0].key_set = true;
    strcpy(s_cfg.allow[1].name, "ha");
    s_cfg.allow[1].node = HA;              /* no pinned key */
    s_cfg.n_allow = 2;
    s_cfg.require_pki = true;
    s_cfg.window_s = 180;
    strcpy(s_cfg.open_cmds, "S, STATUS,ping");
    strcpy(s_cfg.commands, "LOCK,UNLOCK,START,STOP");
    ml_auth_state_init(&s_st);
}

/* a decoded text DM; pki with `key` when key != NULL */
static const ml_packet_t *dm(uint32_t from, uint32_t id, const uint8_t *key,
                             const char *text)
{
    memset(&s_pkt, 0, sizeof(s_pkt));
    s_pkt.from = from;
    s_pkt.to = ME;
    s_pkt.id = id;
    s_pkt.decoded = true;
    s_pkt.portnum = ML_PORT_TEXT;
    snprintf(s_text, sizeof(s_text), "%s", text);
    s_pkt.payload = (const uint8_t *)s_text;
    s_pkt.payload_len = (uint16_t)strlen(s_text);
    if (key != NULL)
    {
        s_pkt.pki = true;
        s_pkt.pubkey_len = 32;
        memcpy(s_pkt.pubkey, key, 32);
    }
    return &s_pkt;
}

static int64_t s_now_us;

/* every call is 25 s after the last: the per-sender reply gap (20 s) and
 * the open-word gap (10 s) never hide what these tests look at */
static ml_verdict_t check(const ml_packet_t *p)
{
    s_now_us += 25 * 1000000LL;
    return ml_auth_check(&s_cfg, &s_st, p, ME, NOW, true, s_now_us, NULL, &s_cmd);
}

static void test_accept_timed_and_args(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 1, KEY_J, "lock 1796871725")));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("", s_cmd.args);
    TEST_ASSERT_EQUAL_INT64(1796871725LL, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(0, s_cmd.sender);

    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT,
                          check(dm(USER, 2, KEY_J, "  START  10  min 1796871726 ")));
    TEST_ASSERT_EQUAL_STRING("START", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("10 min", s_cmd.args);

    /* the sender with no pinned key: any key, but PKI */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(HA, 3, KEY_X, "STOP 1796871700")));
    TEST_ASSERT_EQUAL_INT(1, s_cmd.sender);
}

static void test_open_commands_need_no_time(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 10, KEY_J, "status")));
    TEST_ASSERT_EQUAL_STRING("STATUS", s_cmd.cmd);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 11, KEY_J, "PING")));
    /* open works without a clock; the same packet twice is a replay */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT,
                          ml_auth_check(&s_cfg, &s_st, dm(USER, 12, KEY_J, "s"), ME,
                                        0, false, s_now_us + 30000000LL, NULL,
                                        &s_cmd));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 12, KEY_J, "s")));
}

static void test_not_for_us_is_ignored(void)
{
    setup();
    const ml_packet_t *p = dm(USER, 1, KEY_J, "LOCK 1796871725");

    s_pkt.to = ML_NODE_BCAST;
    TEST_ASSERT_EQUAL_INT(ML_V_IGNORE, check(p));
    s_pkt.to = ME;
    s_pkt.portnum = ML_PORT_ROUTING;
    TEST_ASSERT_EQUAL_INT(ML_V_IGNORE, check(p));
    s_pkt.portnum = ML_PORT_TEXT;
    s_pkt.decoded = false;
    TEST_ASSERT_EQUAL_INT(ML_V_IGNORE, check(p));
    s_pkt.decoded = true;
    s_pkt.from = ME;
    TEST_ASSERT_EQUAL_INT(ML_V_IGNORE, check(p));
    TEST_ASSERT_EQUAL_INT(ML_V_IGNORE,
                          ml_auth_check(&s_cfg, &s_st, dm(USER, 1, KEY_J, "S"), 0, NOW,
                                        true, 0, NULL, &s_cmd));
}

static void test_sender_and_key_gate(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_STRANGER, check(dm(0x12345678, 1, KEY_J, "S")));
    TEST_ASSERT_EQUAL_INT(-1, s_cmd.sender);
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, check(dm(USER, 2, NULL, "S")));
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, check(dm(USER, 3, KEY_X, "S")));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, check(dm(HA, 4, NULL, "S")));

    /* PKI not required: an unpinned sender may use the channel; a pinned
     * one still needs its key */
    s_cfg.require_pki = false;
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(HA, 5, NULL, "S")));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, check(dm(USER, 6, NULL, "S")));

    /* a short key never matches */
    s_cfg.require_pki = true;
    dm(USER, 7, KEY_J, "S");
    s_pkt.pubkey_len = 31;
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, check(&s_pkt));
}

static void test_format_and_unknown(void)
{
    setup();
    /* a timed word without a time is a challenge request now (2026-12-10) */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, check(dm(USER, 1, KEY_J, "LOCK")));
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, check(dm(USER, 2, KEY_J, "   ")));
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, check(dm(USER, 3, KEY_J, "LO-CK 1796871725")));
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT,
                          check(dm(USER, 4, KEY_J, "ABCDEFGHIJKLMNOP 1796871725")));
    /* a short number is an argument, not a time */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, check(dm(HA, 5, KEY_X, "START 10")));
    TEST_ASSERT_EQUAL_STRING("10", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, check(dm(USER, 6, KEY_J, "HORN 1796871725")));

    s_cfg.commands[0] = '\0';                /* any word */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 7, KEY_J, "HORN 1796871725")));
}

static void test_time_window(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_NO_CLOCK,
                          ml_auth_check(&s_cfg, &s_st, dm(USER, 1, KEY_J, "LOCK 1796871725"),
                                        ME, NOW, false, 0, NULL, &s_cmd));
    char t[40];
    snprintf(t, sizeof(t), "LOCK %lld", NOW - 181);
    TEST_ASSERT_EQUAL_INT(ML_V_STALE, check(dm(USER, 2, KEY_J, t)));
    snprintf(t, sizeof(t), "LOCK %lld", NOW + 181);
    TEST_ASSERT_EQUAL_INT(ML_V_FUTURE, check(dm(USER, 3, KEY_J, t)));
    snprintf(t, sizeof(t), "LOCK %lld", NOW - 180);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 4, KEY_J, t)));
    snprintf(t, sizeof(t), "LOCK %lld", NOW + 180);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 5, KEY_J, t)));
}

static void test_before_boot_and_replay(void)
{
    char t[40];

    setup();
    s_st.boot_epoch = NOW - 10;
    snprintf(t, sizeof(t), "LOCK %lld", NOW - 20);
    TEST_ASSERT_EQUAL_INT(ML_V_BEFORE_BOOT, check(dm(USER, 1, KEY_J, t)));

    snprintf(t, sizeof(t), "LOCK %lld", NOW - 5);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 2, KEY_J, t)));
    /* the same packet again (same id) */
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 2, KEY_J, t)));
    /* an older time under a new id */
    snprintf(t, sizeof(t), "UNLOCK %lld", NOW - 6);
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 3, KEY_J, t)));
    /* the same second under a new id is refused too (strictly newer); the
     * next second passes; times are per sender */
    snprintf(t, sizeof(t), "UNLOCK %lld", NOW - 5);
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 4, KEY_J, t)));
    snprintf(t, sizeof(t), "UNLOCK %lld", NOW - 4);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 5, KEY_J, t)));
    snprintf(t, sizeof(t), "LOCK %lld", NOW - 6);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(HA, 6, KEY_X, t)));
}

static void test_replay_after_ring_eviction(void)
{
    char t[40];

    /* the review's case: LOCK T accepted, 16 other DMs push its id out of
     * the seen ring, the very same packet comes back inside the window */
    setup();
    snprintf(t, sizeof(t), "LOCK %lld", NOW - 30);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 777, KEY_J, t)));
    for (uint32_t id = 1000; id < 1000 + ML_SEEN_MAX; id++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(HA, id, KEY_X, "S")));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 777, KEY_J, t)));
}

static void test_cut_commands_are_refused(void)
{
    char t[260];

    setup();
    s_cfg.commands[0] = '\0';
    /* args of 48 characters (one over) */
    snprintf(t, sizeof(t), "ECHO %s 1796871725",
             "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, check(dm(USER, 1, KEY_J, t)));
    /* 47 characters fit */
    snprintf(t, sizeof(t), "ECHO %s 1796871725",
             "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa");
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 2, KEY_J, t)));
    /* 25 words */
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT,
                          check(dm(USER, 3, KEY_J, "E a b c d e f g h i j k l m n o p q r "
                                                   "s t u v w 1796871726")));
    /* over 200 bytes */
    memset(t, 'x', 201);
    t[0] = 'E';
    t[1] = ' ';
    t[201] = '\0';
    dm(USER, 4, KEY_J, "");
    s_pkt.payload = (const uint8_t *)t;
    s_pkt.payload_len = 201;
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, check(&s_pkt));
}

static void test_seen_ring_wraps(void)
{
    setup();
    for (uint32_t id = 100; id < 100 + ML_SEEN_MAX; id++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, id, KEY_J, "S")));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, check(dm(USER, 100, KEY_J, "S")));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 200, KEY_J, "S")));
    /* 100 fell out of the ring: only the time guards a timed command now */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, check(dm(USER, 100, KEY_J, "S")));
}

static void test_parse_node_key_and_words(void)
{
    uint32_t n = 0;
    uint8_t k[32];

    TEST_ASSERT_TRUE(ml_parse_node("!1a2b3c9c", &n));
    TEST_ASSERT_EQUAL_HEX32(USER, n);
    TEST_ASSERT_TRUE(ml_parse_node("!1A2B3C9C", &n));
    TEST_ASSERT_TRUE(ml_parse_node("439041180", &n));
    TEST_ASSERT_EQUAL_HEX32(USER, n);
    TEST_ASSERT_FALSE(ml_parse_node("!", &n));
    TEST_ASSERT_FALSE(ml_parse_node("!123456789", &n));
    TEST_ASSERT_FALSE(ml_parse_node("!12g4", &n));
    TEST_ASSERT_FALSE(ml_parse_node("abc", &n));
    TEST_ASSERT_FALSE(ml_parse_node("0", &n));
    TEST_ASSERT_FALSE(ml_parse_node("!ffffffff", &n));
    TEST_ASSERT_FALSE(ml_parse_node("4294967296", &n));
    TEST_ASSERT_FALSE(ml_parse_node("", &n));
    TEST_ASSERT_FALSE(ml_parse_node(NULL, &n));

    TEST_ASSERT_TRUE(ml_parse_key("5e1f2a7c3b9d4e608172a3b4c5d6e7f8"
                                  "0912a3b4c5d6e7f8091a2b3c4d5e6f0a", k));
    TEST_ASSERT_EQUAL_HEX8(0x5e, k[0]);
    TEST_ASSERT_EQUAL_HEX8(0x0a, k[31]);
    TEST_ASSERT_FALSE(ml_parse_key("95ac", k));
    TEST_ASSERT_FALSE(ml_parse_key("zzac9535640a60525a03e3a12e4f6e7f"
                                   "0912a3b4c5d6e7f8091a2b3c4d5e6f0a", k));

    /* the same key as the Meshtastic app shows it (base64), 2026-12-26 */
    uint8_t h[32];
    TEST_ASSERT_TRUE(ml_parse_key("5e1f2a7c3b9d4e608172a3b4c5d6e7f8"
                                  "0912a3b4c5d6e7f8091a2b3c4d5e6f0a", h));
    memset(k, 0, sizeof(k));
    TEST_ASSERT_TRUE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn+AkSo7TF1uf4CRorPE1ebwo=", k));
    TEST_ASSERT_EQUAL_MEMORY(h, k, 32);
    memset(k, 0, sizeof(k));
    TEST_ASSERT_TRUE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn+AkSo7TF1uf4CRorPE1ebwo", k));
    TEST_ASSERT_EQUAL_MEMORY(h, k, 32);          /* without the '=' */
    memset(k, 0, sizeof(k));
    TEST_ASSERT_TRUE(ml_parse_key(" Xh8qfDudTmCBcqO0xdbn-AkSo7TF1uf4CRorPE1ebwo= ", k));
    TEST_ASSERT_EQUAL_MEMORY(h, k, 32);          /* spaces, URL-safe '-' */
    TEST_ASSERT_TRUE(ml_parse_key(" 5e1f2a7c3b9d4e608172a3b4c5d6e7f8"
                                  "0912a3b4c5d6e7f8091a2b3c4d5e6f0a ", k));
    TEST_ASSERT_EQUAL_MEMORY(h, k, 32);          /* hex with spaces */
    /* wrong length, a bad character, non-zero padding bits, '=' elsewhere */
    TEST_ASSERT_FALSE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn+AkSo7TF1uf4CRorPE1ebw=", k));
    TEST_ASSERT_FALSE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn*AkSo7TF1uf4CRorPE1ebwo=", k));
    TEST_ASSERT_FALSE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn+AkSo7TF1uf4CRorPE1ebwp=", k));
    TEST_ASSERT_FALSE(ml_parse_key("Xh8qfDudTmCBcqO0xdbn+AkSo7TF1uf4CRorPE1eb=o=", k));
    TEST_ASSERT_FALSE(ml_parse_key("", k));
    TEST_ASSERT_FALSE(ml_parse_key("   ", k));

    char b[12];
    ml_node_str(USER, b, sizeof(b));
    TEST_ASSERT_EQUAL_STRING("!1a2b3c9c", b);

    for (int v = ML_V_ACCEPT; v <= ML_V_LOCK_NOTICE; v++)
    {
        TEST_ASSERT_NOT_EQUAL(0, strcmp("?", ml_verdict_word((ml_verdict_t)v)));
    }
}

void run_auth_tests(void)
{
    RUN_TEST(test_accept_timed_and_args);
    RUN_TEST(test_open_commands_need_no_time);
    RUN_TEST(test_not_for_us_is_ignored);
    RUN_TEST(test_sender_and_key_gate);
    RUN_TEST(test_format_and_unknown);
    RUN_TEST(test_time_window);
    RUN_TEST(test_before_boot_and_replay);
    RUN_TEST(test_replay_after_ring_eviction);
    RUN_TEST(test_cut_commands_are_refused);
    RUN_TEST(test_seen_ring_wraps);
    RUN_TEST(test_parse_node_key_and_words);
}
