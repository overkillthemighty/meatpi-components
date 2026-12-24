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
 * @file test_chal2.c
 * @brief Challenge codes, part 2: lockout, slots, gaps, open words
 *        (host tests, 2026-12-10).
 */
#include <stdio.h>
#include <string.h>

#include "mesh_link_pb.h"
#include "test_chal.h"
#include "unity.h"

static void test_lockout_after_three_bad_answers(void)
{
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    /* the replay-guess loop: request, wrong answer, repeated */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 42 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482193, s_cmd.code);          /* the same code */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", 63 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", 84 * SEC));
    /* locked 10 min from the third; its own reply held the gap: silent */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 90 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock 482193", 100 * SEC));
    /* the one notice, when the gap allows; then silence again */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock 482193", 110 * SEC));
    TEST_ASSERT_EQUAL_UINT32(10, s_cmd.code);                /* 574 s: 10 min */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 140 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock 482193", 84 * SEC + 599 * SEC));
    TEST_ASSERT_FALSE(ml_reply_text(ML_V_LOCKED, true, &s_cmd, s_text, 8));
    /* the other sender is not locked */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "lock", 100 * SEC));
    /* then it works again; the old code expired */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC + 600 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
}

static void test_lock_notice_text_and_rounding(void)
{
    char buf[96];

    chal_setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }                                        /* locked until 63 + 600 s */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 70 * SEC));    /* in the gap */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock", 83 * SEC));
    TEST_ASSERT_EQUAL_UINT32(10, s_cmd.code);       /* 580 s -> 10 min */
    /* the notice is sent even with reply_refusals off */
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_LOCK_NOTICE, false, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("too many wrong codes: codes are locked for 10 "
                             "min, wait and then send the command word again", buf);

    chal_setup();                                 /* 61 s left: 2 min; 60 s: 1 min */
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock", 602 * SEC));
    TEST_ASSERT_EQUAL_UINT32(2, s_cmd.code);
    chal_setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock 123456", 603 * SEC));
    TEST_ASSERT_EQUAL_UINT32(1, s_cmd.code);

    /* each lockout gets its own notice */
    chal_setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock", 100 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 700 * SEC));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", (700 + i * 21) * SEC));
    }                                        /* 20 min from 763 s */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("lock", 800 * SEC));
    TEST_ASSERT_EQUAL_UINT32(20, s_cmd.code);        /* 1163 s -> 20 min */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 900 * SEC));
}

static void test_lockout_escalates_and_caps(void)
{
    int64_t t = 0;
    int64_t want_s = ML_CHAL_LOCK_S;

    chal_setup();
    for (int level = 0; level < 14; level++)    /* 5 of them at the cap */
    {
        int64_t t3;

        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", t));
        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", t));
        t += 21 * SEC;
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", t));
        t3 = t;
        TEST_ASSERT_TRUE(is_locked(user("lock", t3 + 25 * SEC)));     /* the notice */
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
    chal_setup();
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

    chal_setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 70 * SEC));
    /* locked out, the epoch form still works */
    snprintf(t, sizeof(t), "lock %lld", NOW);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(t, 71 * SEC));
    TEST_ASSERT_EQUAL_INT64(NOW, s_cmd.t);
    /* and its acceptance ended the lockout (not the escalation level) */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", (84 + i * 21) * SEC));
    }
    /* the escalation level stays: the second lockout is 20 min, not 10 */
    TEST_ASSERT_TRUE(is_locked(user("lock", (147 + 25) * SEC)));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", (147 + 1199) * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", (147 + 1200) * SEC));
    /* a refused epoch command (stale) does not reset anything */
    chal_setup();
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    snprintf(t, sizeof(t), "lock %lld", NOW - 181);
    TEST_ASSERT_EQUAL_INT(ML_V_STALE, user(t, 70 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", 71 * SEC));
}

static void test_slots_per_word(void)
{
    chal_setup();                                 /* four words, four live codes */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo", 42 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 63 * SEC));
    /* a replayed request for another word re-sends, never replaces */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 84 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 85 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo 482195", 86 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("start 482196", 87 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("unlock 482194", 88 * SEC));

    chal_setup();                                 /* full: the LRU slot goes */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo", 42 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 63 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC)); /* touches it */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("stop", 105 * SEC));
    TEST_ASSERT_EQUAL_UINT32(482197, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("stop 482197", 106 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("unlock 482194", 107 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 108 * SEC));

    chal_setup();                                 /* an expired slot goes first */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo", 42 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 63 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 84 * SEC)); /* newest use */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("stop", 125 * SEC)); /* lock expired */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("unlock 482194", 130 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo 482195", 131 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("start 482196", 132 * SEC));

    chal_setup();                                 /* the owner's code survives a flood */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    for (int i = 1; i <= 30; i++)
    {
        user(i % 3 == 0 ? "unlock" : i % 3 == 1 ? "echo" : "start", i * 3 * SEC);
    }
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 95 * SEC));
}

static void test_args_change_and_uncounted_answers(void)
{
    chal_setup();                                 /* owner changed their mind */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo bye 12", 21 * SEC));
    TEST_ASSERT_EQUAL_STRING("bye 12", s_cmd.args);
    TEST_ASSERT_EQUAL_UINT32(482194, s_cmd.code);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo bye 12 482194", 22 * SEC));
    TEST_ASSERT_EQUAL_STRING("bye 12", s_cmd.args);

    chal_setup();                                 /* same args, wrong length: an answer */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 0));
    for (int i = 1; i <= 4; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hello 12", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hello 1234567", 105 * SEC));
    /* never counted: no lockout, the live code still works */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("echo hello 482193", 106 * SEC));

    chal_setup();                                 /* exactly 6 digits counts */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 0));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("echo hello 123456", i * 21 * SEC));
    }
    TEST_ASSERT_TRUE(is_locked(user("echo hello 482193", 70 * SEC)));
}

static void test_level_kept_across_accepts_and_decays(void)
{
    chal_setup();                                 /* attacker keeps guessing */
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }                                        /* level 0: 10 min, until 663 s */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 663 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 670 * SEC));
    /* the owner's success does not reset the level: next lockout is 20 min */
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", (670 + i * 21) * SEC));
    }                                        /* locked until 733 + 1200 */
    TEST_ASSERT_TRUE(is_locked(user("lock", (733 + 25) * SEC)));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", (733 + 1199) * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", (733 + 1200) * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482194", (733 + 1201) * SEC));
    /* and a third: 40 min */
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE,
                              user("lock 100001", (2000 + i * 21) * SEC));
    }
    TEST_ASSERT_TRUE(is_locked(user("lock", (2063 + 25) * SEC)));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", (2063 + 2399) * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", (2063 + 2400) * SEC));

    /* one level per 24 h without a bad answer */
    chal_setup();
    for (int round = 0; round < 2; round++)  /* two lockouts: level 2 */
    {
        int64_t t = round * 2000 * SEC;

        for (int i = 1; i <= 3; i++)
        {
            TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", t + i * 21 * SEC));
        }
    }
    int64_t day = 100000 * SEC;              /* 27.7 h after the last bad one */

    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", day));       /* level 1 */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", day + 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", day + 42 * SEC));
    /* locked 10 min << 1 = 20 min */
    TEST_ASSERT_TRUE(is_locked(user("lock", day + 67 * SEC)));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", day + 42 * SEC + 1199 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", day + 42 * SEC + 1200 * SEC));
    /* no bad answer for 3 days: level back to 0 (10 min) */
    day += 3 * 86400 * SEC;
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", day));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100002", day + 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100003", day + 42 * SEC));
    TEST_ASSERT_TRUE(is_locked(user("lock", day + 67 * SEC)));
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("lock", day + 42 * SEC + 599 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", day + 42 * SEC + 600 * SEC));
}

static void test_refusal_replies_share_the_gap(void)
{
    char t[40];

    chal_setup();                                 /* a flood of malformed packets */
    int replies = 0;

    for (int i = 0; i < 50; i++)
    {
        ml_verdict_t v = user("lo-ck 1", i * SEC / 3);

        if (v == ML_V_FORMAT)
        {
            replies++;
        }
        else
        {
            TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, v);
        }
    }
    TEST_ASSERT_EQUAL_INT(1, replies);
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, user("lo-ck 1", 40 * SEC));

    chal_setup();                                 /* the gap is shared by all replies */
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("horn", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 5 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("horn", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 20 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock 111111", 30 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("horn", 39 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 111111", 40 * SEC));
    /* the other sender has a gap of its own */
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, send_dm(HA, KEY_X, "horn", 41 * SEC));

    /* no clock and a time too far ahead are refusals under the gap too */
    chal_setup();
    snprintf(t, sizeof(t), "lock %lld", NOW);
    make_dm(USER, KEY_J, t);
    TEST_ASSERT_EQUAL_INT(ML_V_NO_CLOCK, run_pkt(false, 0));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(false, 30 * SEC));  /* same packet */
    snprintf(t, sizeof(t), "lock %lld", NOW + 1);
    make_dm(USER, KEY_J, t);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, run_pkt(false, 10 * SEC));
    snprintf(t, sizeof(t), "lock %lld", NOW + 181);
    TEST_ASSERT_EQUAL_INT(ML_V_FUTURE, send_dm(USER, KEY_J, t, 40 * SEC));
    snprintf(t, sizeof(t), "lock %lld", NOW + 182);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, send_dm(USER, KEY_J, t, 41 * SEC));

    /* a replied refusal is remembered: its immediate repeat is a replay */
    chal_setup();
    make_dm(USER, KEY_J, "horn");
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, run_pkt(true, 0));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 60 * SEC));
    make_dm(USER, KEY_J, "lo-ck 1");
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, run_pkt(true, 80 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 81 * SEC));
}

static void test_one_open_command_per_ten_seconds(void)
{
    int runs = 0;

    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("status", 5 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("STATUS", 9 * SEC));
    TEST_ASSERT_EQUAL_STRING("rate_limited", ml_verdict_word(ML_V_CHAL_LIMIT));
    /* whatever the word: one per sender */
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("ping", 5 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("open", 9 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("s", 9 * SEC));
    /* the limited repeats did not move the window */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("ping", 10 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("status", 19 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 20 * SEC));
    /* another sender is independent */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, send_dm(HA, KEY_X, "status", 20 * SEC));

    chal_setup();                            /* a replayed capture, 100 times */
    for (int i = 0; i < 100; i++)
    {
        if (user("status", i * SEC / 10) == ML_V_ACCEPT)
        {
            runs++;
        }
    }
    TEST_ASSERT_EQUAL_INT(1, runs);

    /* the limited packet is remembered too */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("status", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 60 * SEC));

    /* trailing digits stay args */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("open 482193", 0));
    TEST_ASSERT_EQUAL_STRING("482193", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("open 7", 3 * SEC));

    /* independent of the 20 s reply gap, both ways: the worst case is one
     * open command per 10 s plus one challenge-path reply per 20 s */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("lock", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 11 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 20 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("status", 21 * SEC));
}

static void test_reply_is_the_answer_to_send_back(void)
{
    char buf[96];

    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("LOCK 482193", buf);
    /* pasting the exact reply back runs it */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(buf, 5 * SEC));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("", s_cmd.args);

    chal_setup();                            /* with args, and a re-sent code */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello  there", 0));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("ECHO hello there 482193", buf);
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello there", 25 * SEC));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("ECHO hello there 482193", buf);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(buf, 26 * SEC));
    TEST_ASSERT_EQUAL_STRING("hello there", s_cmd.args);

    chal_setup();                            /* leading zeros, lower case paste */
    s_next_rand = 7;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 0));
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_CHALLENGE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("UNLOCK 000007", buf);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("unlock 000007", 1 * SEC));
}

static void test_bare_code_matches_the_newest_slot_only(void)
{
    chal_setup();                            /* four live slots, four words */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello", 42 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 63 * SEC));
    /* an OLDER slot's code is a miss: bad_code, counted, CODE */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("482195", 84 * SEC));
    TEST_ASSERT_EQUAL_STRING("CODE", s_cmd.cmd);
    TEST_ASSERT_EQUAL_INT(1, s_st.chal[0].bad);
    /* the newest (START) is accepted */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("482196", 85 * SEC));
    TEST_ASSERT_EQUAL_STRING("START", s_cmd.cmd);
    TEST_ASSERT_EQUAL_INT64(0, s_cmd.t);
    TEST_ASSERT_EQUAL_INT(0, s_cmd.sender);
    /* then the next newest is ECHO (spaces trimmed) */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("  482195  ", 86 * SEC));
    TEST_ASSERT_EQUAL_STRING("ECHO", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);
    /* LOCK is the oldest: a bare code misses, the full answer still works */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("482193", 87 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("lock 482193", 108 * SEC));
    /* the re-sent code of a word is not newer than a later one */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 42 * SEC));      /* re-sent */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("482194", 43 * SEC));
    TEST_ASSERT_EQUAL_STRING("UNLOCK", s_cmd.cmd);
    /* an accepted bare code clears the reply gap, like a full answer */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("482193", 3 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock", 5 * SEC));
    /* the seen ring applies first */
    TEST_ASSERT_EQUAL_INT(ML_V_REPLAY, run_pkt(true, 60 * SEC));
}

static void test_bare_wrong_code_is_counted_and_replied_once(void)
{
    char buf[64];

    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("111111", 21 * SEC));
    TEST_ASSERT_EQUAL_STRING("CODE", s_cmd.cmd);
    TEST_ASSERT_TRUE(ml_reply_text(ML_V_BAD_CODE, true, &s_cmd, buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING("CODE refused: wrong or old code, send the word "
                             "for a new code", buf);
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user("222222", 30 * SEC));  /* counted */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("333333", 41 * SEC));    /* third */
    /* the live code was not spent, but the path is locked now */
    TEST_ASSERT_FALSE(user("482193", 70 * SEC) == ML_V_ACCEPT);
    TEST_ASSERT_TRUE(is_locked(user("lock 482193", 90 * SEC)));

    chal_setup();                            /* nothing pending at all */
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("482193", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("CODE", s_cmd.cmd);
}

static void test_bare_code_expired_locked_and_other_senders(void)
{
    chal_setup();                            /* expiry */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("482193", 121 * SEC));

    chal_setup();                            /* locked: silent, nothing runs */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    for (int i = 1; i <= 3; i++)
    {
        TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("lock 100001", i * 21 * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("482193", 70 * SEC));    /* in the gap */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCK_NOTICE, user("482193", 83 * SEC));  /* once */
    TEST_ASSERT_EQUAL_INT(ML_V_LOCKED, user("482193", 120 * SEC));

    chal_setup();                            /* codes are per sender */
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, send_dm(HA, KEY_X, "482193", 1 * SEC));
    TEST_ASSERT_EQUAL_STRING("CODE", s_cmd.cmd);
    s_next_rand = 999999;
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, send_dm(HA, KEY_X, "stop", 30 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_BAD_CODE, user("999999", 31 * SEC));      /* not HA's */
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, send_dm(HA, KEY_X, "999999", 32 * SEC));
    TEST_ASSERT_EQUAL_STRING("STOP", s_cmd.cmd);
    TEST_ASSERT_EQUAL_INT(1, s_cmd.sender);

    /* strangers and unproven senders never reach it */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_STRANGER, send_dm(0x11223344u, KEY_J, "482193", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_NOT_PKI, send_dm(USER, NULL, "482193", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_KEY, send_dm(USER, KEY_X, "482193", 3 * SEC));
}

static void test_bare_number_other_lengths(void)
{
    chal_setup();                            /* 5 and 7 digits: not an answer */
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("48219", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("4821930", 21 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("12345678", 42 * SEC));
    for (int i = 0; i < 5; i++)              /* and never counted */
    {
        TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("48219", (63 + i * 21) * SEC));
    }
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock", 200 * SEC));

    chal_setup();                            /* with any word allowed: a word */
    s_cfg.commands[0] = '\0';
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("48219", 0));
    TEST_ASSERT_EQUAL_STRING("48219", s_cmd.cmd);
    /* 6 digits plus args is a word with args, not a bare code */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_UNKNOWN_CMD, user("482193 lock", 0));
}

static void test_trailing_punctuation_is_stripped(void)
{
    char t[40];

    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("lock.", 0));
    TEST_ASSERT_EQUAL_STRING("LOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_STRING("", s_cmd.args);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("LOCK 482193.", 1 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("unlock!", 2 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("482194.", 3 * SEC));      /* bare */
    TEST_ASSERT_EQUAL_STRING("UNLOCK", s_cmd.cmd);
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("start", 4 * SEC));
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user("  482195 ?!., ", 5 * SEC));
    TEST_ASSERT_EQUAL_STRING("START", s_cmd.cmd);
    /* the epoch form too */
    snprintf(t, sizeof(t), "lock %lld.", NOW);
    TEST_ASSERT_EQUAL_INT(ML_V_ACCEPT, user(t, 6 * SEC));
    TEST_ASSERT_EQUAL_INT64(NOW, s_cmd.t);

    /* only at the end: punctuation inside stays */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hi. there", 0));
    TEST_ASSERT_EQUAL_STRING("hi. there", s_cmd.args);
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo a.b, c", 0));
    TEST_ASSERT_EQUAL_STRING("a.b, c", s_cmd.args);
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_CHALLENGE, user("echo hello!", 0));
    TEST_ASSERT_EQUAL_STRING("hello", s_cmd.args);
    /* a mid-text mark does not make a bare code: 482.193 is a word */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, user("482.193", 0));
    /* nothing but punctuation is empty */
    chal_setup();
    TEST_ASSERT_EQUAL_INT(ML_V_FORMAT, user("...", 0));
    TEST_ASSERT_EQUAL_INT(ML_V_CHAL_LIMIT, user(" ?! ", 5 * SEC));
}

void run_chal_tests_2(void)
{
    RUN_TEST(test_lockout_after_three_bad_answers);
    RUN_TEST(test_lock_notice_text_and_rounding);
    RUN_TEST(test_lockout_escalates_and_caps);
    RUN_TEST(test_owner_code_survives_a_guess_run_below_the_limit);
    RUN_TEST(test_epoch_path_and_lockout);
    RUN_TEST(test_slots_per_word);
    RUN_TEST(test_args_change_and_uncounted_answers);
    RUN_TEST(test_level_kept_across_accepts_and_decays);
    RUN_TEST(test_refusal_replies_share_the_gap);
    RUN_TEST(test_one_open_command_per_ten_seconds);
    RUN_TEST(test_reply_is_the_answer_to_send_back);
    RUN_TEST(test_bare_code_matches_the_newest_slot_only);
    RUN_TEST(test_bare_wrong_code_is_counted_and_replied_once);
    RUN_TEST(test_bare_code_expired_locked_and_other_senders);
    RUN_TEST(test_bare_number_other_lengths);
    RUN_TEST(test_trailing_punctuation_is_stripped);
}
