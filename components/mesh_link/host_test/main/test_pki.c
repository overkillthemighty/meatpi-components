/**
 * @file test_pki.c
 * @brief mesh_link_pki: PKI-only sends (who gets pki / which key is pinned),
 *        the allow-list key rule and its exact sentence, refusal numbers,
 *        the sent-id ring and the warning rate limit (2026-12-10).
 */
#include <string.h>

#include "unity.h"

#include "mesh_link_pki.h"
#include "mesh_link_report.h"

#define USER 0x1a2b3c9cu
#define HA   0x3e4f5038u

static const uint8_t KEY_U[32] = { 0x5e, 0x1f, 0x2a, 0x7c, 1, 2, 3, 4 };

static ml_auth_cfg_t s_cfg;

static void setup(bool require)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    strcpy(s_cfg.allow[0].name, "user");
    s_cfg.allow[0].node = USER;
    memcpy(s_cfg.allow[0].key, KEY_U, 32);
    s_cfg.allow[0].key_set = true;
    strcpy(s_cfg.allow[1].name, "ha");
    s_cfg.allow[1].node = HA;                /* no pinned key */
    s_cfg.n_allow = 2;
    s_cfg.require_pki = require;
}

static void test_pki_for_unicast_pins_the_allowed_key(void)
{
    const uint8_t *key = (const uint8_t *)1;

    setup(true);
    TEST_ASSERT_TRUE(ml_pki_for(&s_cfg, USER, &key));
    TEST_ASSERT_EQUAL_PTR(s_cfg.allow[0].key, key);

    TEST_ASSERT_TRUE(ml_pki_for(&s_cfg, HA, &key));     /* allowed, no key */
    TEST_ASSERT_NULL(key);

    TEST_ASSERT_TRUE(ml_pki_for(&s_cfg, 0x2c3d4e5fu, &key));  /* not listed */
    TEST_ASSERT_NULL(key);
}

static void test_pki_for_never_a_broadcast_or_when_off(void)
{
    const uint8_t *key = (const uint8_t *)1;

    setup(true);
    TEST_ASSERT_FALSE(ml_pki_for(&s_cfg, ML_NODE_BCAST, &key));
    TEST_ASSERT_NULL(key);

    setup(false);
    TEST_ASSERT_FALSE(ml_pki_for(&s_cfg, USER, &key));
    TEST_ASSERT_NULL(key);
}

static void test_key_rule_sentence_is_exact(void)
{
    char err[160] = "";

    TEST_ASSERT_TRUE(ml_pki_key_refused(true, "ha", "", err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("allow \"ha\": key required while require_pki is on "
                             "(Security > Public Key in Meshtastic)", err);

    TEST_ASSERT_TRUE(ml_pki_key_refused(true, "ha", NULL, err, sizeof(err)));

    /* a key present is not this rule's business (the format is checked
     * elsewhere), and require_pki off keeps "empty = any key" */
    err[0] = 'x';
    TEST_ASSERT_FALSE(ml_pki_key_refused(true, "ha", "00", err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_pki_key_refused(false, "ha", "", err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_pki_key_refused(false, "ha", NULL, err, sizeof(err)));
    TEST_ASSERT_EQUAL_CHAR('x', err[0]);     /* untouched */

    /* the worst case, a 15-character name, fits the settings manager's
     * SM_ERR_LEN (128) whole, with room */
    char err128[128];
    TEST_ASSERT_TRUE(ml_pki_key_refused(true, "abcdefghijklmno", "", err128,
                                        sizeof(err128)));
    TEST_ASSERT_EQUAL_STRING("allow \"abcdefghijklmno\": key required while "
                             "require_pki is on (Security > Public Key in Meshtastic)",
                             err128);
    TEST_ASSERT_TRUE(strlen(err128) < 110);

    /* a short buffer truncates, never overruns */
    char small[16];
    TEST_ASSERT_TRUE(ml_pki_key_refused(true, "ha", "", small, sizeof(small)));
    TEST_ASSERT_EQUAL_UINT(15, strlen(small));
}

static void test_refusal_numbers(void)
{
    TEST_ASSERT_TRUE(ml_pki_is_refusal(34));     /* PKI_FAILED */
    TEST_ASSERT_TRUE(ml_pki_is_refusal(35));     /* PKI_UNKNOWN_PUBKEY */
    TEST_ASSERT_TRUE(ml_pki_is_refusal(39));     /* PKI_SEND_FAIL_PUBLIC_KEY */
    TEST_ASSERT_FALSE(ml_pki_is_refusal(0));
    TEST_ASSERT_FALSE(ml_pki_is_refusal(5));     /* MAX_RETRANSMIT */
    TEST_ASSERT_FALSE(ml_pki_is_refusal(6));     /* NO_CHANNEL */
    TEST_ASSERT_FALSE(ml_pki_is_refusal(36));
    TEST_ASSERT_FALSE(ml_pki_is_refusal(38));
}

static void test_sent_ring_finds_and_wraps(void)
{
    static ml_sent_t s;
    uint32_t to = 0;

    memset(&s, 0, sizeof(s));
    TEST_ASSERT_FALSE(ml_sent_find(&s, 0, &to, NULL));   /* 0 never matches */

    TEST_ASSERT_FALSE(ml_sent_find(&s, 7, &to, NULL));

    ml_sent_note(&s, 7, USER, 1234);
    int64_t at = 0;
    TEST_ASSERT_TRUE(ml_sent_find(&s, 7, &to, &at));
    TEST_ASSERT_EQUAL_HEX32(USER, to);
    TEST_ASSERT_EQUAL_INT64(1234, at);

    ml_sent_drop(&s, 7);                                 /* the write failed */
    TEST_ASSERT_FALSE(ml_sent_find(&s, 7, &to, NULL));
    ml_sent_drop(&s, 0);                                 /* 0 is never an entry */
    ml_sent_note(&s, 7, USER, 1234);

    for (uint32_t i = 0; i < ML_SENT_MAX; i++)           /* push 7 out */
    {
        ml_sent_note(&s, 100 + i, HA, 5);
    }
    TEST_ASSERT_FALSE(ml_sent_find(&s, 7, &to, NULL));
    TEST_ASSERT_TRUE(ml_sent_find(&s, 100, &to, NULL));
    TEST_ASSERT_EQUAL_HEX32(HA, to);
    TEST_ASSERT_TRUE(ml_sent_find(&s, 100 + ML_SENT_MAX - 1, &to, NULL));
}

static void test_warn_limiter(void)
{
    ml_pki_warn_t w = { 0, 0 };
    uint32_t skipped = 99;
    const int64_t t0 = 5LL * 1000 * 1000;

    TEST_ASSERT_TRUE(ml_pki_warn_due(&w, t0, &skipped));     /* the first */
    TEST_ASSERT_EQUAL_UINT32(0, skipped);
    TEST_ASSERT_FALSE(ml_pki_warn_due(&w, t0 + 1000, NULL));
    TEST_ASSERT_FALSE(ml_pki_warn_due(&w, t0 + ML_PKI_WARN_US - 1, NULL));
    TEST_ASSERT_TRUE(ml_pki_warn_due(&w, t0 + ML_PKI_WARN_US, &skipped));
    TEST_ASSERT_EQUAL_UINT32(2, skipped);                    /* the two held back */
    TEST_ASSERT_FALSE(ml_pki_warn_due(&w, t0 + ML_PKI_WARN_US + 1, NULL));

    ml_pki_warn_t z = { 0, 0 };                              /* a clock at 0 */
    TEST_ASSERT_TRUE(ml_pki_warn_due(&z, 0, NULL));
    TEST_ASSERT_FALSE(ml_pki_warn_due(&z, 10, NULL));
}

#define ME  0x2c3d4e5fu
#define T0  (10LL * 1000 * 1000)

/* every condition failing alone rejects; all true accepts */
static void test_refusal_accept_needs_every_condition(void)
{
    static ml_sent_t s;
    uint32_t to = 0;

    memset(&s, 0, sizeof(s));
    ml_sent_note(&s, 77, USER, T0);

    TEST_ASSERT_TRUE(ml_pki_refusal_accept(&s, ME, ME, 77, 34, 0, T0 + 1000, &to));
    TEST_ASSERT_EQUAL_HEX32(USER, to);
    TEST_ASSERT_TRUE(ml_pki_refusal_accept(&s, ME, ME, 77, 35, 0, T0, NULL));
    TEST_ASSERT_TRUE(ml_pki_refusal_accept(&s, ME, ME, 77, 39, 0,
                                           T0 + ML_REFUSAL_WINDOW_US, NULL));

    /* not a refusal error */
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 0, 0, T0, NULL));
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 6, 0, T0, NULL));
    /* not from our own node (or no node number yet) */
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, HA, 77, 34, 0, T0, NULL));
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, 0, 0, 77, 34, 0, T0, NULL));
    /* an id we did not send PKI-only, or none */
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 78, 34, 0, T0, NULL));
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 0, 34, 0, T0, NULL));
    /* too late (just past the window), or a clock that went backwards */
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 34, 0,
                                            T0 + ML_REFUSAL_WINDOW_US + 1, NULL));
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 34, 0, T0 - 1, NULL));
    /* the node marks anything it received: LORA, MQTT, API... */
    for (uint32_t t = 1; t <= 7; t++)
    {
        TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 34, t, T0, NULL));
    }
    /* a send whose write failed was dropped from the ring */
    ml_sent_drop(&s, 77);
    TEST_ASSERT_FALSE(ml_pki_refusal_accept(&s, ME, ME, 77, 34, 0, T0, NULL));
}

static void test_report_port_257_is_refused(void)
{
    char err[128] = "";

    TEST_ASSERT_TRUE(ml_report_port_refused(257, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("report_port 257 is Meshtastic's ATAK_FORWARDER; "
                             "use 256 (PRIVATE_APP) or 258 to 511", err);
    TEST_ASSERT_FALSE(ml_report_port_refused(256, err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_report_port_refused(258, err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_report_port_refused(511, err, sizeof(err)));
}

void run_pki_tests(void)
{
    RUN_TEST(test_refusal_accept_needs_every_condition);
    RUN_TEST(test_report_port_257_is_refused);
    RUN_TEST(test_pki_for_unicast_pins_the_allowed_key);
    RUN_TEST(test_pki_for_never_a_broadcast_or_when_off);
    RUN_TEST(test_key_rule_sentence_is_exact);
    RUN_TEST(test_refusal_numbers);
    RUN_TEST(test_sent_ring_finds_and_wraps);
    RUN_TEST(test_warn_limiter);
}
