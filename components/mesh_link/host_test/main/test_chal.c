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
 *
 * Fixed fake RNG: 482193 unless a test scripts a sequence. With a constant
 * RNG the no-repeat rule steps the code up: 482193, 482194, ...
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
static uint32_t s_seq[40];
static int s_seq_n;
static int s_seq_i;
static uint32_t s_id;

static const uint8_t KEY_J[32] = { 0x5e, 0x1f, 0x2a, 0x7c, 1, 2, 3, 4 };
static const uint8_t KEY_X[32] = { 0x11, 0x22 };

static uint32_t fake_rng(void)
{
    if (s_seq_n > 0)
    {
        int i = (s_seq_i < s_seq_n) ? s_seq_i++ : s_seq_n - 1;

        return s_seq[i];
    }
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
    s_next_rand = 482193;
    s_seq_n = 0;
    s_seq_i = 0;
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

/* "<word> <code>" for the code of the last challenge */
static ml_verdict_t answer(const char *word, uint32_t code, int64_t at_us)
{
    char t[64];

    snprintf(t, sizeof(t), "%s %06u", word, (unsigned)code);
    return user(t, at_us);
}

static void test_challenge_issued_and_reply_text(void)
{
    char buf[64];

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 5 * SEC));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_UINT32(482193, s_cmd.code);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK code 482193 (2 min)", buf);

    s_next_rand = 7;                         /* leading zeros are kept */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "unlock", 5 * SEC));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("UNLOCK code 000007 (2 min)", buf);

    s_next_rand = 4000123456u;               /* 6 digits from any 32 bits */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 40 * SEC));
    TEST_ASSERT_EQUAL_UINT32(123456, s_cmd.code);
    TEST_ASSERT_EQUAL_STRING("locked", ml_verdict_word(ML_V_LOCKED));
    TEST_ASSERT_EQUAL_STRING("challenge", ml_verdict_word(ML_V_CHALLENGE));
}

static void test_challenge_needs_no_wall_clock(void)
{
    setup();
    make_dm(USER, KEY_J, "lock");
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, run_pkt(false, 0));
    make_dm(USER, KEY_J, "lock 482193");
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, run_pkt(false, 10 * SEC));
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
}

static void test_correct_code_accepted_once(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("Lock 482193", 9 * SEC));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("", s_cmd.args);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(0, s_cmd.sender);
    /* used: a replay of the same answer under a fresh packet id is bad */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 482193", 10 * SEC));
}

static void test_bad_answer_keeps_the_pending_code(void)
{
    char buf[64];

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    /* a replayed old answer 21 s later: bad, reply text, but no harm */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 111111", 22 * SEC));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_BAD_CODE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK refused: bad_code", buf);
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_BAD_CODE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("bad_code", ml_verdict_word(ML_V_BAD_CODE));
    /* the owner's live code still works */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 43 * SEC));
    /* a code with nothing pending (6 digits) is an answer attempt */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 482193", 3 * SEC));
}

static void test_expiry(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 10 * SEC + 120 * SEC));

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 482193", 10 * SEC + 121 * SEC));
}

static void test_code_bound_to_word_and_args(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("unlock 482193", 22 * SEC));

    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hullo 482193", 22 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo 482193", 43 * SEC));
    /* neither spent the code */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo   hello   482193", 64 * SEC));
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);

    setup();                                 /* args added */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hello 482193", 22 * SEC));
}

static void test_reply_gap_and_resend(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 119 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("unlock", 119 * SEC));
    TEST_ASSERT_EQUAL_STRING("rate_limited", ml_verdict_word(ML_V_CHAL_LIMIT));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_CHAL_LIMIT, true, &s_cmd, s_text, 8));
    /* after the gap, the same request re-sends the SAME code */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 120 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482193, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 121 * SEC));
    /* a different word, after the gap, replaces it with a new code */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 140 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
    /* and the first code is gone with it: a fresh one is needed */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 482193", 161 * SEC));
}

static void test_other_args_replace_only_after_the_gap(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo a", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("echo b", 110 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo a 482194", 121 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo b", 142 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo a 482193", 163 * SEC));
}

static void test_accepted_answer_clears_the_gap(void)
{
    setup();                                 /* lock, code, answer, unlock */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 103 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 105 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);   /* never a recent code */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("unlock 482194", 107 * SEC));

    setup();                                 /* a wrong answer does not */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock 111111", 103 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("unlock", 105 * SEC));
}

static void test_senders_are_independent(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    s_next_rand = 999999;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "lock", 2 * SEC));
    TEST_ASSERT_EQUAL_UINT32(999999, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(1, s_cmd.sender);
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 999999", 22 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, send_dm(HA, KEY_X, "lock 999999", 23 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 24 * SEC));
}

static void test_flood_gets_one_reply_per_gap(void)
{
    int replies = 0;

    setup();
    /* 100 replayed requests and bad answers inside 19.9 s */
    for (int i = 0; i < 100; i++)
    {
        ml_verdict_t v = (i % 2) ? user("lock", i * SEC / 5)
                                 : user("lock 123456", i * SEC / 5);

        if (v == ML_V_CHALLENGE || v == ML_V_BAD_CODE)
        {
            replies++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, replies);

    setup();                                 /* requests only */
    replies = 0;
    for (int i = 0; i < 100; i++)
    {
        if (user("lock", i * SEC / 5) == ML_V_CHALLENGE)
        {
            replies++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, replies);
}

static void test_lockout_after_three_bad_answers(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    /* the replay-guess loop: request, wrong answer, repeated */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 42 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482193, s_cmd.code);          /* the same code */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", 63 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", 84 * SEC));
    /* locked 10 min from the third: everything is silent, even the right code */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 90 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock 482193", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock 482193", 84 * SEC + 599 * SEC));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_LOCKED, true, &s_cmd, s_text, 8));
    /* the other sender is not locked */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "lock", 100 * SEC));
    /* then it works again; the old code expired */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC + 600 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
}

static void test_lockout_escalates_and_caps(void)
{
    int64_t t = 0;
    int64_t want_s = ML_CHAL_LOCK_S;

    setup();
    for (int level = 0; level < 12; level++)
    {
        int64_t t3;

        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", t));
        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", t));
        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", t));
        t3 = t;
        TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", t3 + want_s * SEC - 1));
        t = t3 + want_s * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", t));
        want_s *= 2;
        if (want_s > ML_CHAL_LOCK_MAX_S)
        {
            want_s = ML_CHAL_LOCK_MAX_S;
        }
    }
    TEST_ASSERT_EQUAL_INT64(24 * 3600, want_s);
}

static void test_owner_code_survives_a_guess_run_below_the_limit(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", 42 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 63 * SEC));
    /* the success reset the counter: two more bad ones do not lock */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", 84 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", 105 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 126 * SEC));
}

static void test_epoch_path_and_lockout(void)
{
    char t[40];

    setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 70 * SEC));
    /* locked out, the epoch form still works */
    snprintf(t, sizeof(t), "lock %lld", NOW);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(t, 71 * SEC));
    TEST_ASSERT_EQUAL_INT64(NOW, s_cmd.t);
    /* and its acceptance reset the lockout and the escalation */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", (84 + i * 21) * SEC));
    }
    /* first-level lockout again: 10 min, not 20 */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", (147 + 599) * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", (147 + 600) * SEC));
    /* a refused epoch command (stale) does not reset anything */
    setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    snprintf(t, sizeof(t), "lock %lld", NOW - 181);
    TEST_ASSERT_EQUAL_INT(ML_V_STALE, user(t, 70 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 71 * SEC));
}

static void test_codes_are_six_digits_and_never_repeat(void)
{
    uint32_t seen[40];

    setup();
    s_next_rand = 0;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_UINT32(0, s_cmd.code);
    setup();
    s_next_rand = 1000000u + 5u;             /* % 10^6 */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_UINT32(5, s_cmd.code);

    /* a draw that clashes is re-drawn */
    setup();
    s_seq[0] = 5;
    s_seq[1] = 5;
    s_seq[2] = 9;
    s_seq_n = 3;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_UINT32(5, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_UINT32(9, s_cmd.code);

    /* a stuck RNG: 40 codes, none equal to any of the 16 before it */
    setup();
    for (int i = 0; i < 40; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user(i % 2 ? "lock" : "unlock", i * 21 * SEC));
        seen[i] = s_cmd.code;
        for (int k = (i > 16 ? i - 16 : 0); k < i; k++)
        {
            TEST_ASSERT_NOT_EQUAL(seen[k], seen[i]);
        }
    }
}

static void test_token_table(void)
{
    /* no code pending: only exactly 6 digits is an answer attempt */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start 10", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("10", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start 1500", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("1500", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start 12345", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("12345", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start 1234567", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("1234567", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo 12345678", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("12345678", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo 1234567890123", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("1234567890123", s_cmd.args);
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("start 123456", 1 * SEC));
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hi 123456", 1 * SEC));

    /* a code pending for the word: any 1..8 digits is an answer (bad) */
    static const char *const wrong[] =
    {
        "lock 1", "lock 12", "lock 1500", "lock 12345", "lock 1234567",
        "lock 12345678",
    };
    for (size_t i = 0; i < sizeof(wrong) / sizeof(wrong[0]); i++)
    {
        setup();
        TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user(wrong[i], 21 * SEC));
    }
    /* 9..12 digits stay the epoch path (stale here), 13+ are args */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_STALE, user("lock 123456789", 21 * SEC));
    /* pending is per word: START 10 with a LOCK code pending is a request */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start 10", 21 * SEC));
    TEST_ASSERT_EQUAL_STRING("10", s_cmd.args);
    /* an expired code is no code pending */
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock 10", 121 * SEC));
    TEST_ASSERT_EQUAL_STRING("10", s_cmd.args);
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
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 5 * SEC));
}

static void test_open_commands_unaffected(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("open 482193", 2 * SEC));
    TEST_ASSERT_EQUAL_STRING("482193", s_cmd.args);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("open door 0042", 3 * SEC));
    TEST_ASSERT_EQUAL_STRING("door 0042", s_cmd.args);
    /* they leave a pending challenge alone, and run while locked out */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 4 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 5 * SEC));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", (4 + i * 21) * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 70 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 71 * SEC));
}

static void test_unknown_word_never_gets_a_code(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("horn", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("horn 482193", 2 * SEC));
}

static void test_unproven_senders_get_no_challenge(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_STRANGER, send_dm(0x11223344u, KEY_J, "lock", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "lock", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, send_dm(USER, KEY_X, "lock", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(HA, NULL, "lock", 4 * SEC));
    /* none of those issued a code, counted a bad answer or took the gap */
    for (int i = 0; i < 5; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "lock 100001", 5 * SEC));
        TEST_ASSERT_EQUAL_INT(ML_V_KEY, send_dm(USER, KEY_X, "lock 100001", 5 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 6 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "lock 482193", 7 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 9 * SEC));
}

static void test_seen_ring_applies_first(void)
{
    setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 1 * SEC));
    /* the same packet again, long after the gap: a replay, no code */
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 60 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 61 * SEC));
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
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_LOCKED, true, &c, buf, sizeof(buf)));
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
    TEST_ASSERT_EQUAL_STRING("START code 000042 (2 min)", buf);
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
    RUN_TEST(test_bad_answer_keeps_the_pending_code);
    RUN_TEST(test_expiry);
    RUN_TEST(test_code_bound_to_word_and_args);
    RUN_TEST(test_reply_gap_and_resend);
    RUN_TEST(test_other_args_replace_only_after_the_gap);
    RUN_TEST(test_accepted_answer_clears_the_gap);
    RUN_TEST(test_senders_are_independent);
    RUN_TEST(test_flood_gets_one_reply_per_gap);
    RUN_TEST(test_lockout_after_three_bad_answers);
    RUN_TEST(test_lockout_escalates_and_caps);
    RUN_TEST(test_owner_code_survives_a_guess_run_below_the_limit);
    RUN_TEST(test_epoch_path_and_lockout);
    RUN_TEST(test_codes_are_six_digits_and_never_repeat);
    RUN_TEST(test_token_table);
    RUN_TEST(test_epoch_path_unchanged);
    RUN_TEST(test_open_commands_unaffected);
    RUN_TEST(test_unknown_word_never_gets_a_code);
    RUN_TEST(test_unproven_senders_get_no_challenge);
    RUN_TEST(test_seen_ring_applies_first);
    RUN_TEST(test_reply_text_rules);
    RUN_TEST(test_utf8_cut);
}
