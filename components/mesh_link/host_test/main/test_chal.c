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
 * @file test_chal.c
 * @brief Challenge codes for timed commands (host tests, 2026-12-10).
 */
#include <stdio.h>
#include <string.h>

#include "mesh_link_auth.h"
#include "mesh_link_pb.h"
#include "unity.h"

#define ME      0x2c3d4e5fu
#define USER    0x1a2b3c9cu
#define HA      0x3e4f5038u
#define NOW     1796871730LL
#define SEC     1000000LL

static ml_auth_cfg_t s_cfg;
static ml_auth_state_t s_st;
static ml_packet_t s_pkt;
static ml_cmd_t s_cmd;
static char s_text[ML_TEXT_MAX + 1];
static uint32_t s_next_rand;
static uint32_t s_id;

static const uint8_t KEY_J[32] = { 0x5e, 0x1f, 0x2a, 0x7c, 1, 2, 3, 4 };
static const uint8_t KEY_X[32] = { 0x11, 0x22 };

static uint32_t fake_rng(void)
{
    return s_next_rand;
}

static void setup(void)
{
    memset(&s_cfg, 0, sizeof(s_cfg));
    strcpy(s_cfg.allow[0].name, "user");
    s_cfg.allow[0].node = USER;
    memcpy(s_cfg.allow[0].key, KEY_J, 32);
    s_cfg.allow[0].key_set = true;
    strcpy(s_cfg.allow[1].name, "ha");
    s_cfg.allow[1].node = HA;
    s_cfg.n_allow = 2;
    s_cfg.require_pki = true;
    s_cfg.window_s = 180;
    strcpy(s_cfg.open_cmds, "S, STATUS,ping,OPEN");
    strcpy(s_cfg.commands, "LOCK,UNLOCK,START,STOP,ECHO");
    ml_auth_state_init(&s_st);
    s_next_rand = 4821;
    s_id = 100;
}

/* build a text DM; `key` is the sender's key (NULL: not PKI) */
static void make_dm(uint32_t from, const uint8_t *key, const char *text)
{
    memset(&s_pkt, 0, sizeof(s_pkt));
    s_pkt.from = from;
    s_pkt.to = ME;
    s_pkt.id = ++s_id;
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
}

static ml_verdict_t run_pkt(bool clock_ok, int64_t at_us)
{
    return ml_auth_check(&s_cfg, &s_st, &s_pkt, ME, NOW, clock_ok, at_us,
                         fake_rng, &s_cmd);
}

static ml_verdict_t send_dm(uint32_t from, const uint8_t *key, const char *text,
                            int64_t at_us)
{
    make_dm(from, key, text);
    return run_pkt(true, at_us);
}

static ml_verdict_t user(const char *text, int64_t at_us)
{
    return send_dm(USER, KEY_J, text, at_us);
}

static void test_challenge_issued_and_reply_text(void)
{
    char buf[64];

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 5 * SEC));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_UINT16(4821, s_cmd.code);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK code 4821 (2 min)", buf);

    s_next_rand = 7;                         /* leading zeros are kept */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "unlock", 5 * SEC));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("UNLOCK code 0007 (2 min)", buf);

    s_next_rand = 123456789u;                /* 4 digits from any 32 bits */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 40 * SEC));
    TEST_ASSERT_EQUAL_UINT16(6789, s_cmd.code);
}

static void test_challenge_needs_no_wall_clock(void)
{
    setup();
    make_dm(USER, KEY_J, "lock");
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, run_pkt(false, 0));
    make_dm(USER, KEY_J, "lock 4821");
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, run_pkt(false, 10 * SEC));
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
}

static void test_correct_code_accepted_once(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("Lock 4821", 9 * SEC));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("", s_cmd.args);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(0, s_cmd.sender);
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 10 * SEC));
}

static void test_wrong_code_consumes(void)
{
    char buf[64];

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 1111", 2 * SEC));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_BAD_CODE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK refused: bad_code", buf);
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_BAD_CODE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("bad_code", ml_verdict_word(ML_V_BAD_CODE));
    TEST_ASSERT_EQUAL_STRING("challenge", ml_verdict_word(ML_V_CHALLENGE));
    /* the right code no longer works */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 3 * SEC));
    /* a code with nothing pending */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 3 * SEC));
}

static void test_expiry(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 10 * SEC + 120 * SEC));

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 10 * SEC + 121 * SEC));
}

static void test_code_bound_to_word_and_args(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("unlock 4821", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 3 * SEC)); /* consumed */

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hullo 4821", 2 * SEC));

    setup();                                 /* args dropped */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo 4821", 2 * SEC));

    setup();                                 /* spacing is normalised */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo   hello   4821", 2 * SEC));
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);

    setup();                                 /* args added */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hello 4821", 2 * SEC));
}

static void test_rate_limit(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    s_next_rand = 1234;
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 119 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("unlock", 119 * SEC));
    TEST_ASSERT_EQUAL_STRING("rate_limited", ml_verdict_word(ML_V_CHAL_LIMIT));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_CHAL_LIMIT, true, &s_cmd, s_text, 8));
    /* the first code still stands */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 119 * SEC));

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    s_next_rand = 1234;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 120 * SEC));
    TEST_ASSERT_EQUAL_UINT16(1234, s_cmd.code);
    /* the new code replaced the old */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 121 * SEC));

    /* a request is limited again after a wrong answer, an expired or a
     * used code, and plain repeats: the window runs from the last issue */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 1111", 101 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 102 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 120 * SEC));
}

static void test_accepted_answer_clears_the_window(void)
{
    setup();                                 /* lock, code, answer, unlock */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 103 * SEC));
    s_next_rand = 2468;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 105 * SEC));
    TEST_ASSERT_EQUAL_UINT16(2468, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("unlock 2468", 107 * SEC));

    setup();                                 /* a wrong answer does not clear */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 1111", 103 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("unlock", 105 * SEC));

    setup();                                 /* nor a used code's replay */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 101 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 102 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 9999", 103 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 104 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 105 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 106 * SEC));
}

static void test_senders_are_independent(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    s_next_rand = 9999;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "lock", 2 * SEC));
    TEST_ASSERT_EQUAL_UINT16(9999, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(1, s_cmd.sender);
    /* HA's code does not open the user's challenge */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 9999", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, send_dm(HA, KEY_X, "lock 9999", 4 * SEC));

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, send_dm(HA, KEY_X, "lock 4821", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 3 * SEC));
}

static void test_epoch_path_unchanged(void)
{
    char t[40];

    setup();
    snprintf(t, sizeof(t), "lock %lld", NOW);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(t, 1 * SEC));
    TEST_ASSERT_EQUAL_INT64(NOW, s_cmd.t);
    snprintf(t, sizeof(t), "lock %lld", NOW - 1);
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, user(t, 2 * SEC));
    snprintf(t, sizeof(t), "lock %lld", NOW - 181);
    TEST_ASSERT_EQUAL_INT(ML_V_STALE, user(t, 3 * SEC));
    /* a 4-digit token beside an epoch is an argument */
    snprintf(t, sizeof(t), "echo 4821 %lld", NOW + 1);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(t, 4 * SEC));
    TEST_ASSERT_EQUAL_STRING("4821", s_cmd.args);
    /* an epoch does not need or use a challenge, and does not rate-limit */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 5 * SEC));
}

static void test_open_commands_unaffected(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("open 4821", 2 * SEC));
    TEST_ASSERT_EQUAL_STRING("4821", s_cmd.args);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("open door 0042", 3 * SEC));
    TEST_ASSERT_EQUAL_STRING("door 0042", s_cmd.args);
    /* and they leave a pending challenge alone */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 4 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 5 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 6 * SEC));
}

static void test_token_shapes(void)
{
    setup();
    /* 3 and 5 digits are arguments: a request with those args */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo 482", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("482", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("echo 48211", 2 * SEC));
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo 48211", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("48211", s_cmd.args);
    /* an unknown word never gets a code */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("horn", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("horn 4821", 2 * SEC));
}

static void test_unproven_senders_get_no_challenge(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_STRANGER, send_dm(0x11223344u, KEY_J, "lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "lock", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, send_dm(USER, KEY_X, "lock", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(HA, NULL, "lock", 4 * SEC));
    /* none of those issued a code or started the rate limit */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 4821", 5 * SEC));
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 6 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "lock 4821", 7 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, send_dm(USER, KEY_X, "lock 4821", 8 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 9 * SEC));
}

static void test_seen_ring_applies_first(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    /* the same packet again, long after the rate limit: a replay, no code */
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 60 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 4821", 61 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 62 * SEC));
}

static void test_reply_text_rules(void)
{
    char buf[64];
    ml_cmd_t c;

    memset(&c, 0, sizeof(c));
    strcpy(c.cmd, "LOCK");
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_STALE, true, &c, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_REPLAY, true, &c, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_BEFORE_BOOT, true, &c, buf, sizeof(buf)));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_FORMAT, false, &c, buf, sizeof(buf)));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_FORMAT, true, &c, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK refused: format", buf);
    c.cmd[0] = '\0';
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_FORMAT, true, &c, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("? refused: format", buf);
    /* a challenge is answered even with reply_refusals off */
    c.code = 42;
    strcpy(c.cmd, "START");
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, false, &c, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("START code 0042 (2 min)", buf);
}

static void test_utf8_cut(void)
{
    char s[260];

    memset(s, 'a', sizeof(s));
    TEST_ASSERT_EQUAL_UINT(10, ml_utf8_cut(s, 10));
    TEST_ASSERT_EQUAL_UINT(200, ml_utf8_cut(s, 250));
    s[199] = (char)0xC3;                     /* a 2-byte letter across the cut */
    s[200] = (char)0xA9;
    TEST_ASSERT_EQUAL_UINT(199, ml_utf8_cut(s, 250));
}

void run_chal_tests(void)
{
    RUN_TEST(test_challenge_issued_and_reply_text);
    RUN_TEST(test_challenge_needs_no_wall_clock);
    RUN_TEST(test_correct_code_accepted_once);
    RUN_TEST(test_wrong_code_consumes);
    RUN_TEST(test_expiry);
    RUN_TEST(test_code_bound_to_word_and_args);
    RUN_TEST(test_rate_limit);
    RUN_TEST(test_accepted_answer_clears_the_window);
    RUN_TEST(test_senders_are_independent);
    RUN_TEST(test_epoch_path_unchanged);
    RUN_TEST(test_open_commands_unaffected);
    RUN_TEST(test_token_shapes);
    RUN_TEST(test_unproven_senders_get_no_challenge);
    RUN_TEST(test_seen_ring_applies_first);
    RUN_TEST(test_reply_text_rules);
    RUN_TEST(test_utf8_cut);
}
