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
 * @file test_ble_conn_stream.c
 * @brief Host tests (2026-12-31) of the stream mode of ble.subscribe: the queue
 *        keeps every notification in order, the gap a replaced or dropped one
 *        leaves, the subscription's flag and the sentences of its options.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble_conn.h"

static addon_cq_t q;

static addon_cev_t nev(uint8_t chr, uint8_t val, bool stream)
{
    addon_cev_t e;

    memset(&e, 0, sizeof(e));
    e.kind = ADDON_CEV_NOTIFY;
    e.svc[0] = 1;
    e.chr[0] = chr;
    e.data[0] = val;
    e.len = 1;
    e.stream = stream;
    return e;
}

static void put(uint8_t chr, uint8_t val, bool stream, addon_cq_put_t want)
{
    addon_cev_t e = nev(chr, val, stream);

    TEST_ASSERT_EQUAL(want, addon_cq_put(&q, &e));
}

static void take(uint8_t chr, uint8_t val, bool gap)
{
    addon_cev_t o;

    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL_UINT8(chr, o.chr[0]);
    TEST_ASSERT_EQUAL_UINT8(val, o.data[0]);
    TEST_ASSERT_EQUAL(gap, o.gap);
}

void test_conn_stream_queue_in_order(void)
{
    addon_cq_reset(&q);

    for (uint8_t k = 0; k < 5; k++)
    {
        put(7, k, true, ADDON_CQ_PUT);          /* the same characteristic: none replaced */
    }

    TEST_ASSERT_EQUAL_UINT32(0, q.dropped);

    for (uint8_t k = 0; k < 5; k++)
    {
        take(7, k, false);
    }

    TEST_ASSERT_FALSE(addon_cq_pending(&q));
}

void test_conn_stream_off_still_replaces(void)
{
    addon_cq_reset(&q);
    put(7, 1, false, ADDON_CQ_PUT);
    put(7, 2, false, ADDON_CQ_REPLACED);
    put(8, 9, true, ADDON_CQ_PUT);
    put(8, 10, true, ADDON_CQ_PUT);              /* a stream one beside a plain one */
    TEST_ASSERT_EQUAL_UINT32(1, q.dropped);
    take(7, 2, true);                            /* the value that replaced one: gap */
    take(8, 9, false);
    take(8, 10, false);
    put(7, 3, false, ADDON_CQ_PUT);
    take(7, 3, false);                           /* the gap was reported once */
}

void test_conn_stream_full_drops_oldest_gap_per_chr(void)
{
    addon_cq_reset(&q);

    for (uint8_t k = 0; k < ADDON_CONN_Q; k++)   /* 8 of chr 7, in order */
    {
        put(7, k, true, ADDON_CQ_PUT);
    }

    put(5, 100, true, ADDON_CQ_MADE_ROOM);       /* chr 7's value 0 goes */
    TEST_ASSERT_EQUAL_UINT32(1, q.dropped);
    TEST_ASSERT_EQUAL(ADDON_CONN_Q, q.count);

    take(7, 1, true);                            /* the next of chr 7 tells the gap */

    for (uint8_t k = 2; k < ADDON_CONN_Q; k++)
    {
        take(7, k, false);                       /* ... and only once */
    }

    take(5, 100, false);                         /* another characteristic: no gap */
    TEST_ASSERT_FALSE(addon_cq_pending(&q));
}

void test_conn_stream_gap_waits_for_next(void)
{
    addon_cev_t o;

    addon_cq_reset(&q);

    for (uint8_t k = 0; k < ADDON_CONN_Q; k++)
    {
        put(7, k, true, ADDON_CQ_PUT);
    }

    put(7, 50, true, ADDON_CQ_MADE_ROOM);
    put(7, 51, true, ADDON_CQ_MADE_ROOM);
    TEST_ASSERT_EQUAL_UINT32(2, q.dropped);

    for (uint8_t k = 0; k < 6; k++)              /* values 2..7, then 50 and 51 */
    {
        TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
        TEST_ASSERT_EQUAL(k == 0, o.gap);
    }

    /* other events never carry the flag */
    addon_cq_reset(&q);
    put(7, 0, false, ADDON_CQ_PUT);
    put(7, 1, false, ADDON_CQ_REPLACED);
    addon_cev_t r;

    memset(&r, 0, sizeof(r));
    r.kind = ADDON_CEV_READ;
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &r));
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL(ADDON_CEV_NOTIFY, o.kind);
    TEST_ASSERT_TRUE(o.gap);
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_FALSE(o.gap);
}

void test_conn_stream_csubs_flag(void)
{
    static addon_csubs_t t;
    uint8_t s[16] = { 1 }, c[16] = { 7 };
    bool existed;

    addon_csubs_clear(&t);
    TEST_ASSERT_FALSE(addon_csubs_stream(&t, s, c));            /* not subscribed */
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed));
    TEST_ASSERT_FALSE(existed);
    TEST_ASSERT_FALSE(addon_csubs_stream(&t, s, c));
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, true, &existed)); /* again: the flag follows */
    TEST_ASSERT_TRUE(existed);
    TEST_ASSERT_TRUE(addon_csubs_stream(&t, s, c));
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed));
    TEST_ASSERT_FALSE(addon_csubs_stream(&t, s, c));
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, true, &existed));
    TEST_ASSERT_TRUE(addon_csubs_remove(&t, s, c));
    TEST_ASSERT_FALSE(addon_csubs_stream(&t, s, c));
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed)); /* a new entry: its own flag */
    TEST_ASSERT_FALSE(addon_csubs_stream(&t, s, c));
}

void test_conn_stream_options(void)
{
    char msg[ADDON_BO_MSG];

    TEST_ASSERT_TRUE(addon_conn_sub_opt_key_ok("stream", msg, sizeof(msg)));
    TEST_ASSERT_FALSE(addon_conn_sub_opt_key_ok("streams", msg, sizeof(msg)));
    TEST_ASSERT_EQUAL_STRING("ble.subscribe: unknown option streams: the only one is stream",
                             msg);
    TEST_ASSERT_FALSE(addon_conn_sub_opt_key_ok("", msg, sizeof(msg)));
    TEST_ASSERT_EQUAL_STRING("ble.subscribe: unknown option : the only one is stream", msg);
    TEST_ASSERT_FALSE(addon_conn_sub_opt_key_ok("Stream", msg, sizeof(msg)));
    addon_conn_msg_opt_type(msg, sizeof(msg), "subscribe", "stream", ADDON_BO_BOOL);
    TEST_ASSERT_EQUAL_STRING("ble.subscribe: stream must be true or false", msg);

    /* a long key is cut and the sentence still fits the 80 of an error message */
    TEST_ASSERT_FALSE(addon_conn_sub_opt_key_ok(
        "abcdefghijklmnopqrstuvwxyz0123456789", msg, sizeof(msg)));
    TEST_ASSERT_TRUE(strlen(msg) < ADDON_BO_MSG);
    TEST_ASSERT_NOT_NULL(strstr(msg, "abcdefghijklmnopqrstuvwx:"));
}
