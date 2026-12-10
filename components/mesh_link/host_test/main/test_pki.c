/**
 * @file test_pki.c
 * @brief mesh_link_pki: PKI-only sends (who gets pki / which key is pinned),
 *        the allow-list key rule and its exact sentence, refusal numbers,
 *        the sent-id ring and the warning rate limit (2026-12-10).
 */
#include <string.h>

#include "unity.h"

#include "mesh_link_pki.h"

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
    TEST_ASSERT_EQUAL_STRING("allow \"ha\": key is required while require_pki is "
                             "on (64 hex digits; GET /api/mesh lists a sender's "
                             "key under recent)", err);

    TEST_ASSERT_TRUE(ml_pki_key_refused(true, "ha", NULL, err, sizeof(err)));

    /* a key present is not this rule's business (the format is checked
     * elsewhere), and require_pki off keeps "empty = any key" */
    err[0] = 'x';
    TEST_ASSERT_FALSE(ml_pki_key_refused(true, "ha", "00", err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_pki_key_refused(false, "ha", "", err, sizeof(err)));
    TEST_ASSERT_FALSE(ml_pki_key_refused(false, "ha", NULL, err, sizeof(err)));
    TEST_ASSERT_EQUAL_CHAR('x', err[0]);     /* untouched */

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
    TEST_ASSERT_FALSE(ml_sent_find(&s, 0, &to));         /* 0 never matches */
    TEST_ASSERT_FALSE(ml_sent_find(&s, 7, &to));

    ml_sent_note(&s, 7, USER);
    TEST_ASSERT_TRUE(ml_sent_find(&s, 7, &to));
    TEST_ASSERT_EQUAL_HEX32(USER, to);

    for (uint32_t i = 0; i < ML_SENT_MAX; i++)           /* push 7 out */
    {
        ml_sent_note(&s, 100 + i, HA);
    }
    TEST_ASSERT_FALSE(ml_sent_find(&s, 7, &to));
    TEST_ASSERT_TRUE(ml_sent_find(&s, 100, &to));
    TEST_ASSERT_EQUAL_HEX32(HA, to);
    TEST_ASSERT_TRUE(ml_sent_find(&s, 100 + ML_SENT_MAX - 1, &to));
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

void run_pki_tests(void)
{
    RUN_TEST(test_pki_for_unicast_pins_the_allowed_key);
    RUN_TEST(test_pki_for_never_a_broadcast_or_when_off);
    RUN_TEST(test_key_rule_sentence_is_exact);
    RUN_TEST(test_refusal_numbers);
    RUN_TEST(test_sent_ring_finds_and_wraps);
    RUN_TEST(test_warn_limiter);
}
