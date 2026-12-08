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

/** @file test_main.c
 *  @brief Host tests for the transmit log's pure core: chip line assembly
 *         from chunks, CAN frame and line formatting, the text ring with
 *         its cursors, the file naming / pruning / rotation rules.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "tx_log_core.h"

#define MAX_LINES 8

static txl_asm_t s_a;
static char s_pay[MAX_LINES][TXL_PAYLOAD_MAX + 8];
static char s_who[MAX_LINES][TXL_TASK_MAX + 1];
static uint32_t s_when[MAX_LINES];
static int s_n;

void setUp(void)
{
    txl_asm_init(&s_a);
    memset(s_pay, 0, sizeof(s_pay));
    memset(s_who, 0, sizeof(s_who));
    memset(s_when, 0, sizeof(s_when));
    s_n = 0;
}

void tearDown(void)
{
}

static void on_line(void *ctx, uint32_t up, const char *task, const char *pay)
{
    (void)ctx;

    if (s_n < MAX_LINES)
    {
        strcpy(s_pay[s_n], pay);
        strcpy(s_who[s_n], task);
        s_when[s_n] = up;
    }

    s_n++;
}

static void feed(uint32_t now, const char *task, const char *s)
{
    txl_asm_feed(&s_a, now, task, (const uint8_t *)s, strlen(s), on_line,
                 NULL);
}

/* ---- chip line assembly ---- */

static void test_command_then_lone_cr(void)
{
    feed(10, "autopid", "ATSH7E4");
    TEST_ASSERT_EQUAL_INT(0, s_n);
    TEST_ASSERT_TRUE(txl_asm_pending(&s_a));
    feed(11, "autopid", "\r");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("ATSH7E4", s_pay[0]);
    TEST_ASSERT_FALSE(txl_asm_pending(&s_a));
}

static void test_command_rest_and_cr_in_three_writes(void)
{
    feed(5, "apid_dtc", "AT");
    feed(6, "apid_dtc", "SH7E4");
    feed(7, "apid_dtc", "\r");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("ATSH7E4", s_pay[0]);
}

static void test_crlf_is_one_end(void)
{
    feed(1, "t", "22432D\r\n");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("22432D", s_pay[0]);
}

static void test_empty_lines_not_reported(void)
{
    feed(1, "t", "\r\r\n\n");
    TEST_ASSERT_EQUAL_INT(0, s_n);
    feed(2, "t", "ATZ\r\r");
    TEST_ASSERT_EQUAL_INT(1, s_n);
}

static void test_several_commands_in_one_write(void)
{
    feed(1, "t", "ATZ\rATE0\rATL0\r");
    TEST_ASSERT_EQUAL_INT(3, s_n);
    TEST_ASSERT_EQUAL_STRING("ATZ", s_pay[0]);
    TEST_ASSERT_EQUAL_STRING("ATE0", s_pay[1]);
    TEST_ASSERT_EQUAL_STRING("ATL0", s_pay[2]);
}

static void test_line_carries_first_byte_time_and_task(void)
{
    feed(100, "obd_chip_rx", "AT");
    feed(250, "obd_chip_rx", "Z\r");
    TEST_ASSERT_EQUAL_UINT32(100, s_when[0]);
    TEST_ASSERT_EQUAL_STRING("obd_chip_rx", s_who[0]);
}

static void test_other_task_ends_the_pending_line(void)
{
    feed(1, "autopid", "0100");
    feed(2, "httpd", "ATZ\r");
    TEST_ASSERT_EQUAL_INT(2, s_n);
    TEST_ASSERT_EQUAL_STRING("0100", s_pay[0]);
    TEST_ASSERT_EQUAL_STRING("autopid", s_who[0]);
    TEST_ASSERT_EQUAL_STRING("ATZ", s_pay[1]);
    TEST_ASSERT_EQUAL_STRING("httpd", s_who[1]);
}

static void test_flush_reports_pending_and_is_idempotent(void)
{
    feed(1, "t", "0100");
    txl_asm_flush(&s_a, on_line, NULL);
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("0100", s_pay[0]);
    txl_asm_flush(&s_a, on_line, NULL);
    TEST_ASSERT_EQUAL_INT(1, s_n);
}

static void test_overlong_line_is_cut_with_dots(void)
{
    char big[200];

    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    feed(1, "t", big);
    feed(2, "t", "\r");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_UINT32(TXL_PAYLOAD_MAX + 3, strlen(s_pay[0]));
    TEST_ASSERT_EQUAL_STRING("...", s_pay[0] + TXL_PAYLOAD_MAX);
    TEST_ASSERT_EQUAL_CHAR('A', s_pay[0][TXL_PAYLOAD_MAX - 1]);
}

static void test_exactly_max_is_not_cut(void)
{
    char s[TXL_PAYLOAD_MAX + 2];

    memset(s, 'B', TXL_PAYLOAD_MAX);
    s[TXL_PAYLOAD_MAX] = '\r';
    s[TXL_PAYLOAD_MAX + 1] = '\0';
    feed(1, "t", s);
    TEST_ASSERT_EQUAL_UINT32(TXL_PAYLOAD_MAX, strlen(s_pay[0]));
}

static void test_after_a_cut_the_next_line_is_whole(void)
{
    char big[150];

    memset(big, 'A', sizeof(big) - 1);
    big[sizeof(big) - 1] = '\0';
    feed(1, "t", big);
    feed(2, "t", "\rATZ\r");
    TEST_ASSERT_EQUAL_INT(2, s_n);
    TEST_ASSERT_EQUAL_STRING("ATZ", s_pay[1]);
}

static void test_non_printables_become_hex_escapes(void)
{
    static const uint8_t raw[] = { 0x01, 'A', 0xFF, 0x7F, 0x00, '\r' };

    txl_asm_feed(&s_a, 1, "t", raw, sizeof(raw), on_line, NULL);
    TEST_ASSERT_EQUAL_STRING("\\x01A\\xFF\\x7F\\x00", s_pay[0]);
}

static void test_an_escape_is_never_split_by_the_cut(void)
{
    char s[TXL_PAYLOAD_MAX + 8];

    memset(s, 'C', TXL_PAYLOAD_MAX - 2);
    s[TXL_PAYLOAD_MAX - 2] = '\x01'; /* needs 4, only 2 left */
    s[TXL_PAYLOAD_MAX - 1] = '\r';
    s[TXL_PAYLOAD_MAX] = '\0';
    feed(1, "t", s);
    TEST_ASSERT_EQUAL_UINT32(TXL_PAYLOAD_MAX - 2 + 3, strlen(s_pay[0]));
    TEST_ASSERT_EQUAL_STRING("CCC...", s_pay[0] + TXL_PAYLOAD_MAX - 5);
}

static void test_task_name_cut_cleaned_and_defaulted(void)
{
    char line[TXL_LINE_MAX];

    txl_fmt_line(line, sizeof(line), 1, -1, "a_very_long_task_name", "chip",
                 "X");
    TEST_ASSERT_EQUAL_STRING("1,,a_very_long_,chip,X\n", line);
    txl_fmt_line(line, sizeof(line), 1, -1, "a,b", "chip", "X");
    TEST_ASSERT_EQUAL_STRING("1,,a_b,chip,X\n", line);
    txl_fmt_line(line, sizeof(line), 1, -1, NULL, "chip", "X");
    TEST_ASSERT_EQUAL_STRING("1,,-,chip,X\n", line);
}

/* ---- formatting ---- */

static void test_can_standard_frame(void)
{
    static const uint8_t d[8] = { 2, 1, 0x0C, 0, 0, 0, 0, 0 };
    char out[48];

    txl_fmt_can(out, sizeof(out), 0x7E4, false, false, 8, d);
    TEST_ASSERT_EQUAL_STRING("7E4 8 02 01 0C 00 00 00 00 00", out);
}

static void test_can_low_standard_id_is_three_digits(void)
{
    static const uint8_t d[1] = { 0xAB };
    char out[48];

    txl_fmt_can(out, sizeof(out), 0x07, false, false, 1, d);
    TEST_ASSERT_EQUAL_STRING("007 1 AB", out);
}

static void test_can_extended_frame(void)
{
    static const uint8_t d[3] = { 1, 2, 3 };
    char out[48];

    txl_fmt_can(out, sizeof(out), 0x10240097, true, false, 3, d);
    TEST_ASSERT_EQUAL_STRING("10240097x 3 01 02 03", out);
    txl_fmt_can(out, sizeof(out), 0x123, true, false, 0, d);
    TEST_ASSERT_EQUAL_STRING("00000123x 0", out);
}

static void test_can_remote_frames(void)
{
    char out[48];

    txl_fmt_can(out, sizeof(out), 0x7E4, false, true, 2, NULL);
    TEST_ASSERT_EQUAL_STRING("7E4r 2", out);
    txl_fmt_can(out, sizeof(out), 0x10240097, true, true, 0, NULL);
    TEST_ASSERT_EQUAL_STRING("10240097xr 0", out);
}

static void test_can_every_dlc_and_clamp(void)
{
    static const uint8_t d[8] = { 0xA0, 0xA1, 0xA2, 0xA3, 0xA4, 0xA5, 0xA6,
                                  0xA7 };
    char out[48];

    for (uint8_t dlc = 0; dlc <= 8; dlc++)
    {
        size_t n = txl_fmt_can(out, sizeof(out), 0x100, false, false, dlc, d);

        TEST_ASSERT_EQUAL_UINT32(5u + 3u * dlc, n);
        TEST_ASSERT_EQUAL_UINT32(strlen(out), n);
    }

    txl_fmt_can(out, sizeof(out), 0x100, false, false, 15, d);
    TEST_ASSERT_EQUAL_STRING("100 8 A0 A1 A2 A3 A4 A5 A6 A7", out);
}

static void test_can_small_buffer_is_cut_not_overrun(void)
{
    static const uint8_t d[8] = { 1, 2, 3, 4, 5, 6, 7, 8 };
    char out[12];

    size_t n = txl_fmt_can(out, sizeof(out), 0x7E4, false, false, 8, d);

    TEST_ASSERT_TRUE(n < sizeof(out));
    TEST_ASSERT_EQUAL_UINT32(strlen(out), n);
    TEST_ASSERT_EQUAL_STRING("7E4 8 01 02", out); /* cut at a whole byte */
}

static void test_line_with_and_without_epoch(void)
{
    char line[TXL_LINE_MAX];
    size_t n = txl_fmt_line(line, sizeof(line), 1234, 1765000000123LL,
                            "autopid", "chip", "ATSH7E4");

    TEST_ASSERT_EQUAL_STRING("1234,1765000000123,autopid,chip,ATSH7E4\n",
                             line);
    TEST_ASSERT_EQUAL_UINT32(strlen(line), n);
    txl_fmt_line(line, sizeof(line), 5, -1, "esp_timer", "note", "can init");
    TEST_ASSERT_EQUAL_STRING("5,,esp_timer,note,can init\n", line);
}

static void test_line_payload_newlines_become_spaces(void)
{
    char line[TXL_LINE_MAX];

    txl_fmt_line(line, sizeof(line), 1, -1, "t", "note", "a\nb\rc");
    TEST_ASSERT_EQUAL_STRING("1,,t,note,a b c\n", line);
}

static void test_line_always_ends_in_newline_when_cut(void)
{
    char line[24];
    size_t n = txl_fmt_line(line, sizeof(line), 1, -1, "t", "note",
                            "0123456789012345678901234567890");

    TEST_ASSERT_EQUAL_UINT32(strlen(line), n);
    TEST_ASSERT_EQUAL_CHAR('\n', line[n - 1]);
    TEST_ASSERT_TRUE(n < sizeof(line));
}

static void test_line_uptime_and_filter_since(void)
{
    const char *in = "10,,t,chip,A\n20,,t,chip,B\n30,,t,note,C\n";
    char out[64];

    TEST_ASSERT_EQUAL_UINT32(20, txl_line_uptime("20,,t,chip,B\n"));
    TEST_ASSERT_EQUAL_UINT32(0, txl_line_uptime("junk"));
    TEST_ASSERT_EQUAL_UINT32(strlen(in), txl_filter_since(in, strlen(in), 0,
                                                           out));
    memset(out, 0, sizeof(out));
    size_t n = txl_filter_since(in, strlen(in), 20, out);

    TEST_ASSERT_EQUAL_UINT32(strlen("20,,t,chip,B\n30,,t,note,C\n"), n);
    TEST_ASSERT_EQUAL_STRING("20,,t,chip,B\n30,,t,note,C\n", out);
    TEST_ASSERT_EQUAL_UINT32(0, txl_filter_since(in, strlen(in), 31, out));
}

/* ---- the text ring ---- */

static char s_rb[64];
static txl_ring_t s_r;
static char s_rd[128];

static void ring_fresh(void)
{
    memset(s_rb, 0, sizeof(s_rb));
    txl_ring_init(&s_r, s_rb, sizeof(s_rb));
}

static bool push(const char *line)
{
    return txl_ring_push(&s_r, line, strlen(line));
}

static void test_ring_push_and_read_all(void)
{
    uint64_t cur = 0;

    ring_fresh();
    TEST_ASSERT_TRUE(push("aaa\n"));
    TEST_ASSERT_TRUE(push("bbbb\n"));
    memset(s_rd, 0, sizeof(s_rd));
    TEST_ASSERT_EQUAL_UINT32(9, txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd)));
    TEST_ASSERT_EQUAL_STRING("aaa\nbbbb\n", s_rd);
    TEST_ASSERT_EQUAL_UINT64(9, cur);
    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd)));
}

static void test_ring_wraps_and_keeps_lines_whole(void)
{
    uint64_t cur = 0;
    char line[16];

    ring_fresh();

    for (int i = 0; i < 30; i++)
    {
        snprintf(line, sizeof(line), "L%02d-xxxxx\n", i); /* 10 bytes */
        TEST_ASSERT_TRUE(push(line));
    }

    TEST_ASSERT_TRUE(s_r.dropped_lines > 0);
    memset(s_rd, 0, sizeof(s_rd));
    size_t n = txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd));

    TEST_ASSERT_TRUE(n > 0 && n <= sizeof(s_rb));
    TEST_ASSERT_EQUAL_UINT32(0, n % 10);
    TEST_ASSERT_EQUAL_CHAR('L', s_rd[0]);
    TEST_ASSERT_EQUAL_STRING_LEN("L29-xxxxx\n", s_rd + n - 10, 10);
}

static void test_ring_drops_oldest_lines_and_counts(void)
{
    uint64_t cur = 0;

    ring_fresh();

    for (int i = 0; i < 8; i++)
    {
        char line[16];

        snprintf(line, sizeof(line), "%d-123456789\n", i); /* 12 bytes */
        push(line);
    }

    /* 64 B holds 5 of 12 B: the oldest 3 were pushed out */
    TEST_ASSERT_EQUAL_UINT32(3, s_r.dropped_lines);
    txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd));
    TEST_ASSERT_EQUAL_CHAR('3', s_rd[0]);
}

static void test_ring_reader_behind_the_start_jumps_forward(void)
{
    uint64_t cur = 3; /* mid-line of something long gone */

    ring_fresh();

    for (int i = 0; i < 10; i++)
    {
        push("0123456789ab\n");
    }

    size_t n = txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd));

    TEST_ASSERT_EQUAL_UINT32(0, n % 13);
    TEST_ASSERT_EQUAL_UINT64(s_r.end, cur);
    TEST_ASSERT_TRUE(n >= 13);
}

static void test_ring_small_read_returns_whole_lines_and_resumes(void)
{
    uint64_t cur = 0;

    ring_fresh();
    push("aaaa\n");
    push("bbbb\n");
    push("cccc\n");
    TEST_ASSERT_EQUAL_UINT32(10, txl_ring_read(&s_r, &cur, s_rd, 12));
    TEST_ASSERT_EQUAL_STRING_LEN("aaaa\nbbbb\n", s_rd, 10);
    TEST_ASSERT_EQUAL_UINT32(5, txl_ring_read(&s_r, &cur, s_rd, 12));
    TEST_ASSERT_EQUAL_STRING_LEN("cccc\n", s_rd, 5);
}

static void test_ring_cap_below_one_line_reads_nothing(void)
{
    uint64_t cur = 0;

    ring_fresh();
    push("longer line\n");
    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_read(&s_r, &cur, s_rd, 5));
    TEST_ASSERT_EQUAL_UINT64(0, cur);
}

static void test_ring_refuses_bad_lines(void)
{
    char big[80];

    ring_fresh();
    memset(big, 'x', sizeof(big));
    big[sizeof(big) - 1] = '\n';
    TEST_ASSERT_FALSE(txl_ring_push(&s_r, big, sizeof(big)));
    TEST_ASSERT_FALSE(push("no newline"));
    TEST_ASSERT_FALSE(txl_ring_push(&s_r, "", 0));
    TEST_ASSERT_EQUAL_UINT64(0, s_r.end);
}

static void test_ring_pending_and_cursor_past_the_end(void)
{
    uint64_t cur = 0;

    ring_fresh();
    push("abc\n");
    TEST_ASSERT_EQUAL_UINT64(4, txl_ring_pending(&s_r, 0));
    TEST_ASSERT_EQUAL_UINT64(0, txl_ring_pending(&s_r, 4));
    TEST_ASSERT_EQUAL_UINT64(0, txl_ring_pending(&s_r, 99));
    cur = 99;
    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd)));
    TEST_ASSERT_EQUAL_UINT64(4, cur);
}

/* ---- files ---- */

static void test_file_name_format(void)
{
    char name[32];

    TEST_ASSERT_EQUAL_UINT32(16, txl_file_name(name, sizeof(name), 42, 3));
    TEST_ASSERT_EQUAL_STRING("tx_000042_03.csv", name);
    txl_file_name(name, sizeof(name), 1234567, 0);
    TEST_ASSERT_EQUAL_STRING("tx_1234567_00.csv", name);
    TEST_ASSERT_EQUAL_UINT32(0, txl_file_name(name, 8, 42, 3));
}

static void test_file_key_accepts_only_our_names(void)
{
    uint32_t key = 0;

    TEST_ASSERT_TRUE(txl_file_key("tx_000042_03.csv", &key));
    TEST_ASSERT_EQUAL_UINT32(4203, key);
    TEST_ASSERT_FALSE(txl_file_key("tx_000042_03.csv.bak", &key));
    TEST_ASSERT_FALSE(txl_file_key("devlog_17.log", &key));
    TEST_ASSERT_FALSE(txl_file_key("tx_000042_100.csv", &key));
    TEST_ASSERT_FALSE(txl_file_key("tx_42.csv", &key));
    TEST_ASSERT_FALSE(txl_file_key("", &key));
}

static void test_prune_victims_are_the_oldest_boots_then_parts(void)
{
    uint32_t keys[] = { 5001, 4300, 5000, 4301, 5002 };

    TEST_ASSERT_EQUAL_INT(3, txl_prune_select(keys, 5, 2, 0));
    TEST_ASSERT_EQUAL_UINT32(4300, keys[0]);
    TEST_ASSERT_EQUAL_UINT32(4301, keys[1]);
    TEST_ASSERT_EQUAL_UINT32(5000, keys[2]);
}

static void test_prune_never_picks_the_current_boot(void)
{
    /* the current id (3) is the LOWEST: it is spared, the next oldest go */
    uint32_t keys[] = { 500, 301, 300, 400, 600 };

    TEST_ASSERT_EQUAL_INT(2, txl_prune_select(keys, 5, 3, 3));
    TEST_ASSERT_EQUAL_UINT32(400, keys[0]);
    TEST_ASSERT_EQUAL_UINT32(500, keys[1]);
}

static void test_prune_spares_every_part_of_the_current_boot(void)
{
    uint32_t keys[] = { 701, 700, 100, 702 };

    /* keep 1 but the 3 files of id 7 are protected: only id 1 goes */
    TEST_ASSERT_EQUAL_INT(1, txl_prune_select(keys, 4, 1, 7));
    TEST_ASSERT_EQUAL_UINT32(100, keys[0]);
}

static void test_choose_id_missing_counter_and_files(void)
{
    TEST_ASSERT_EQUAL_UINT32(1, txl_choose_id(0, 0));      /* a new card */
    TEST_ASSERT_EQUAL_UINT32(8, txl_choose_id(0, 7));      /* no counter */
    TEST_ASSERT_EQUAL_UINT32(12, txl_choose_id(12, 7));    /* the counter */
    TEST_ASSERT_EQUAL_UINT32(8, txl_choose_id(3, 7));      /* stale counter */
    TEST_ASSERT_EQUAL_UINT32(8, txl_choose_id(8, 7));
    TEST_ASSERT_EQUAL_UINT32(1, txl_choose_id(0, 0xFFFFFFFFu)); /* wrap */
}

static void test_choose_id_clamps_the_counter_to_the_key_range(void)
{
    /* id * 100 + 99 must fit a uint32: the last good id is 42949671 */
    TEST_ASSERT_EQUAL_UINT32(42949671u, txl_choose_id(42949671u, 5));
    TEST_ASSERT_EQUAL_UINT32(6, txl_choose_id(42949672u, 5)); /* as missing */
    TEST_ASSERT_EQUAL_UINT32(6, txl_choose_id(0xFFFFFFFFu, 5));
    TEST_ASSERT_EQUAL_UINT32(1, txl_choose_id(0, 42949671u)); /* none left */
    TEST_ASSERT_TRUE(42949671ull * 100 + 99 <= 0xFFFFFFFFull);}

static void test_prune_under_the_cap_deletes_nothing(void)
{
    uint32_t keys[] = { 3, 1, 2 };

    TEST_ASSERT_EQUAL_INT(0, txl_prune_select(keys, 3, 3, 0));
    TEST_ASSERT_EQUAL_INT(0, txl_prune_select(keys, 3, 60, 0));
    TEST_ASSERT_EQUAL_INT(0, txl_prune_select(keys, 0, 60, 0));
    TEST_ASSERT_EQUAL_INT(3, txl_prune_select(keys, 3, 0, 0));
}

static void test_ring_counts_lines_lost_before_the_writer_had_them(void)
{
    ring_fresh();

    for (int i = 0; i < 5; i++) /* 5 x 12 B: the writer reads none */
    {
        push("0123456789a\n");
    }

    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_take_lost(&s_r));
    push("0123456789a\n"); /* 6th: one unread line pushed out */
    push("0123456789a\n");
    TEST_ASSERT_EQUAL_UINT32(2, txl_ring_take_lost(&s_r));
    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_take_lost(&s_r)); /* cleared */
}

static void test_ring_lines_the_writer_took_are_not_lost(void)
{
    uint64_t cur = 0;

    ring_fresh();

    for (int i = 0; i < 5; i++)
    {
        push("0123456789a\n");
    }

    txl_ring_read(&s_r, &cur, s_rd, sizeof(s_rd));
    s_r.watch = cur; /* the writer has them on the card */
    push("0123456789a\n");
    push("0123456789a\n");
    TEST_ASSERT_EQUAL_UINT32(2, s_r.dropped_lines);
    TEST_ASSERT_EQUAL_UINT32(0, txl_ring_take_lost(&s_r));
}

static void test_monitor_stop_space_is_its_own_line(void)
{
    feed(7, "autopid", " ");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("<space: monitor stop>", s_pay[0]);
    TEST_ASSERT_EQUAL_UINT32(7, s_when[0]);
    TEST_ASSERT_FALSE(txl_asm_pending(&s_a));
}

static void test_a_space_inside_a_command_is_just_text(void)
{
    feed(1, "t", "AT");
    feed(2, "t", " ");
    feed(3, "t", "Z\r");
    TEST_ASSERT_EQUAL_INT(1, s_n);
    TEST_ASSERT_EQUAL_STRING("AT Z", s_pay[0]);
    feed(4, "t", "  \r"); /* two spaces are a line, not a stop */
    TEST_ASSERT_EQUAL_STRING("  ", s_pay[1]);
}

static void test_decimal_text(void)
{
    char out[24];

    TEST_ASSERT_EQUAL_UINT32(1, txl_fmt_u64(out, 0));
    TEST_ASSERT_EQUAL_STRING("0", out);
    txl_fmt_u64(out, 4294967295u);
    TEST_ASSERT_EQUAL_STRING("4294967295", out);
    TEST_ASSERT_EQUAL_UINT32(20, txl_fmt_u64(out, 18446744073709551615ull));
    TEST_ASSERT_EQUAL_STRING("18446744073709551615", out);
}

static void test_rotation_decision(void)
{
    TEST_ASSERT_FALSE(txl_rotate_needed(0, 5000, 1000)); /* empty takes it */
    TEST_ASSERT_FALSE(txl_rotate_needed(900, 100, 1000)); /* exactly full */
    TEST_ASSERT_TRUE(txl_rotate_needed(900, 101, 1000));
    TEST_ASSERT_TRUE(txl_rotate_needed(1000, 1, 1000));
    TEST_ASSERT_FALSE(txl_rotate_needed(10, 20, 1000));
    TEST_ASSERT_TRUE(txl_rotate_needed(0xFFFFFFF0u, 0x20, 0xFFFFFFFFu));
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_command_then_lone_cr);
    RUN_TEST(test_command_rest_and_cr_in_three_writes);
    RUN_TEST(test_crlf_is_one_end);
    RUN_TEST(test_empty_lines_not_reported);
    RUN_TEST(test_several_commands_in_one_write);
    RUN_TEST(test_line_carries_first_byte_time_and_task);
    RUN_TEST(test_other_task_ends_the_pending_line);
    RUN_TEST(test_flush_reports_pending_and_is_idempotent);
    RUN_TEST(test_overlong_line_is_cut_with_dots);
    RUN_TEST(test_exactly_max_is_not_cut);
    RUN_TEST(test_after_a_cut_the_next_line_is_whole);
    RUN_TEST(test_non_printables_become_hex_escapes);
    RUN_TEST(test_an_escape_is_never_split_by_the_cut);
    RUN_TEST(test_task_name_cut_cleaned_and_defaulted);
    RUN_TEST(test_can_standard_frame);
    RUN_TEST(test_can_low_standard_id_is_three_digits);
    RUN_TEST(test_can_extended_frame);
    RUN_TEST(test_can_remote_frames);
    RUN_TEST(test_can_every_dlc_and_clamp);
    RUN_TEST(test_can_small_buffer_is_cut_not_overrun);
    RUN_TEST(test_line_with_and_without_epoch);
    RUN_TEST(test_line_payload_newlines_become_spaces);
    RUN_TEST(test_line_always_ends_in_newline_when_cut);
    RUN_TEST(test_line_uptime_and_filter_since);
    RUN_TEST(test_ring_push_and_read_all);
    RUN_TEST(test_ring_wraps_and_keeps_lines_whole);
    RUN_TEST(test_ring_drops_oldest_lines_and_counts);
    RUN_TEST(test_ring_reader_behind_the_start_jumps_forward);
    RUN_TEST(test_ring_small_read_returns_whole_lines_and_resumes);
    RUN_TEST(test_ring_cap_below_one_line_reads_nothing);
    RUN_TEST(test_ring_refuses_bad_lines);
    RUN_TEST(test_ring_pending_and_cursor_past_the_end);
    RUN_TEST(test_file_name_format);
    RUN_TEST(test_file_key_accepts_only_our_names);
    RUN_TEST(test_prune_victims_are_the_oldest_boots_then_parts);
    RUN_TEST(test_prune_under_the_cap_deletes_nothing);
    RUN_TEST(test_prune_never_picks_the_current_boot);
    RUN_TEST(test_prune_spares_every_part_of_the_current_boot);
    RUN_TEST(test_choose_id_missing_counter_and_files);
    RUN_TEST(test_choose_id_clamps_the_counter_to_the_key_range);
    RUN_TEST(test_ring_counts_lines_lost_before_the_writer_had_them);
    RUN_TEST(test_ring_lines_the_writer_took_are_not_lost);
    RUN_TEST(test_monitor_stop_space_is_its_own_line);
    RUN_TEST(test_a_space_inside_a_command_is_just_text);
    RUN_TEST(test_decimal_text);
    RUN_TEST(test_rotation_decision);
    UNITY_END();
}
