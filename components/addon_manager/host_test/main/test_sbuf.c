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
 * @file test_sbuf.c
 * @brief The serial stream buffer: segments at gaps, losses and quiet
 *        markers, a full buffer and a full segment ring, and a fuzz of
 *        chunk boundaries and read sizes in which every byte comes out
 *        once and in order, every loss is told, and every gap lands on
 *        the right byte. The write rate. A writer and a reader on two
 *        threads at once: nothing torn, every byte kept or told lost.
 */
#include <pthread.h>
#include <sched.h>
#include <string.h>

#include "unity.h"

#include "addon_sbuf.h"

static addon_sbuf_t sb;
static uint8_t out[ADDON_SBUF_SIZE];

void test_sbuf_segments(void)
{
    bool gap;
    uint32_t dropped;
    int64_t t;

    addon_sbuf_reset(&sb);
    TEST_ASSERT_FALSE(addon_sbuf_pending(&sb));
    TEST_ASSERT_EQUAL(-1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));

    TEST_ASSERT_EQUAL(3, addon_sbuf_put(&sb, (const uint8_t *)"abc", 3,
                                        true, 0, 100));
    TEST_ASSERT_EQUAL(2, addon_sbuf_put(&sb, (const uint8_t *)"de", 2,
                                        false, 0, 101));
    TEST_ASSERT_EQUAL(1, addon_sbuf_put(&sb, (const uint8_t *)"f", 1,
                                        false, 7, 102));
    TEST_ASSERT_TRUE(addon_sbuf_pending(&sb));

    /* one delivery a segment: "abcde" with its gap, "f" with its loss */
    TEST_ASSERT_EQUAL(5, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_EQUAL_MEMORY("abcde", out, 5);
    TEST_ASSERT_TRUE(gap);
    TEST_ASSERT_EQUAL_UINT32(0, dropped);
    TEST_ASSERT_EQUAL_INT64(100, t);
    TEST_ASSERT_EQUAL(1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_FALSE(gap);
    TEST_ASSERT_EQUAL_UINT32(7, dropped);
    TEST_ASSERT_EQUAL_INT64(102, t);
    TEST_ASSERT_FALSE(addon_sbuf_pending(&sb));
    TEST_ASSERT_EQUAL(-1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));

    /* a quiet line: an empty delivery with the gap, once */
    TEST_ASSERT_EQUAL(0, addon_sbuf_put(&sb, NULL, 0, true, 0, 200));
    TEST_ASSERT_TRUE(addon_sbuf_pending(&sb));
    TEST_ASSERT_EQUAL(0, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_TRUE(gap);
    TEST_ASSERT_EQUAL_INT64(200, t);
    TEST_ASSERT_EQUAL(-1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));

    /* the reader took everything: the next bytes' time is their own */
    TEST_ASSERT_EQUAL(2, addon_sbuf_put(&sb, (const uint8_t *)"gh", 2,
                                        false, 0, 300));
    TEST_ASSERT_EQUAL(2, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_FALSE(gap);
    TEST_ASSERT_EQUAL_INT64(300, t);

    /* a delivery is split at max; the flags go with the first part */
    TEST_ASSERT_EQUAL(6, addon_sbuf_put(&sb, (const uint8_t *)"ijklmn", 6,
                                        true, 2, 400));
    TEST_ASSERT_EQUAL(4, addon_sbuf_get(&sb, out, 4, &gap, &dropped, &t));
    TEST_ASSERT_TRUE(gap);
    TEST_ASSERT_EQUAL_UINT32(2, dropped);
    TEST_ASSERT_EQUAL(2, addon_sbuf_get(&sb, out, 4, &gap, &dropped, &t));
    TEST_ASSERT_EQUAL_MEMORY("mn", out, 2);
    TEST_ASSERT_FALSE(gap);
    TEST_ASSERT_EQUAL_UINT32(0, dropped);
}

void test_sbuf_full(void)
{
    static uint8_t big[ADDON_SBUF_SIZE + 100];
    bool gap;
    uint32_t dropped;
    int64_t t;

    memset(big, 'x', sizeof(big));
    addon_sbuf_reset(&sb);

    /* the buffer: what fits is kept, the rest is the caller's drop */
    TEST_ASSERT_EQUAL(ADDON_SBUF_SIZE,
                      addon_sbuf_put(&sb, big, sizeof(big), false, 0, 1));
    TEST_ASSERT_EQUAL(0, addon_sbuf_put(&sb, big, 10, true, 100, 2));
    TEST_ASSERT_EQUAL(0, addon_sbuf_put(&sb, NULL, 0, false, 10, 3));
    TEST_ASSERT_EQUAL(ADDON_SBUF_SIZE,
                      addon_sbuf_get(&sb, out, sizeof(out), &gap, &dropped,
                                     &t));
    TEST_ASSERT_EQUAL_UINT32(0, dropped);
    TEST_ASSERT_EQUAL(-1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));

    /* the losses held back are told with the next segment */
    TEST_ASSERT_EQUAL(1, addon_sbuf_put(&sb, big, 1, false, 5, 4));
    TEST_ASSERT_EQUAL(1, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_EQUAL_UINT32(115, dropped);

    /* the segment ring: markers fill it, then nothing new is kept */
    addon_sbuf_reset(&sb);

    for (int i = 0; i < ADDON_SBUF_SEGS; i++)
    {
        (void)addon_sbuf_put(&sb, NULL, 0, true, 0, i);
    }

    TEST_ASSERT_EQUAL(0, addon_sbuf_put(&sb, big, 3, true, 0, 99));
    TEST_ASSERT_EQUAL(0, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_EQUAL(0, addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t));
    TEST_ASSERT_EQUAL(2, addon_sbuf_put(&sb, big, 2, true, 3, 100));

    int n = 0;

    while (addon_sbuf_get(&sb, out, 64, &gap, &dropped, &t) >= 0 && n < 99)
    {
        n++;
    }

    TEST_ASSERT_EQUAL(ADDON_SBUF_SEGS - 1, n);  /* 30 markers, then the bytes */
    TEST_ASSERT_EQUAL_UINT32(3, dropped);
    TEST_ASSERT_TRUE(gap);
    TEST_ASSERT_FALSE(addon_sbuf_pending(&sb));
}

static uint32_t s_rand;

static uint32_t rnd(void)
{
    s_rand ^= s_rand << 13;
    s_rand ^= s_rand >> 17;
    s_rand ^= s_rand << 5;
    return s_rand;
}

/* the byte at stream position i */
static uint8_t at(uint32_t i)
{
    return (uint8_t)(i * 131u + (i >> 8));
}

/* what the writer kept: which kept positions start with a gap */
static bool s_gap_at[200000];
static uint32_t map[200000];        /* kept index -> stream position */

void test_sbuf_fuzz(void)
{
    static uint8_t chunk[200];

    for (uint32_t seed = 1; seed <= 6; seed++)
    {
        uint32_t offered = 0;   /* stream positions the device sent       */
        uint32_t kept = 0;      /* kept by the buffer                     */
        uint32_t read = 0;      /* came out                               */
        uint64_t lost_in = 0;   /* the caller's drops, handed in          */
        uint64_t lost_out = 0;  /* drops told                             */
        uint32_t carry = 0;     /* the caller's drops not handed in yet   */

        s_rand = 0x2545F491u * seed;
        addon_sbuf_reset(&sb);
        memset(s_gap_at, 0, sizeof(s_gap_at));

        for (int step = 0; step < 30000 && offered < 190000; step++)
        {
            if (rnd() % 3 != 0)
            {
                size_t len = (rnd() % 8 == 0) ? 0 : 1 + rnd() % 64;
                bool gap = rnd() % 5 == 0;

                for (size_t i = 0; i < len; i++)
                {
                    chunk[i] = at(offered + (uint32_t)i);
                }

                size_t n = addon_sbuf_put(&sb, chunk, len, gap, carry,
                                          step);

                lost_in += carry;
                carry = (uint32_t)(len - n);

                if (n > 0 && gap)
                {
                    s_gap_at[kept] = true;
                }

                for (size_t i = 0; i < n; i++)
                {
                    map[kept + i] = offered + (uint32_t)i;
                }

                kept += (uint32_t)n;
                offered += (uint32_t)len;
            }
            else
            {
                size_t max = 1 + rnd() % 300;
                bool gap;
                uint32_t dropped;
                int64_t t;
                int n = addon_sbuf_get(&sb, out, max, &gap, &dropped, &t);

                if (n < 0)
                {
                    continue;
                }

                lost_out += dropped;

                if (n > 0)
                {
                    TEST_ASSERT_EQUAL(s_gap_at[read], gap);
                }

                for (int i = 0; i < n; i++)
                {
                    TEST_ASSERT_TRUE(read < kept);
                    TEST_ASSERT_EQUAL_UINT8(at(map[read]), out[i]);
                    TEST_ASSERT_TRUE(i == 0 || !s_gap_at[read]);
                    read++;
                }
            }
        }

        /* drain, then a marker carries the last losses */
        bool gap;
        uint32_t dropped;
        int64_t t;
        int n;

        while ((n = addon_sbuf_get(&sb, out, 1024, &gap, &dropped, &t)) >= 0)
        {
            lost_out += dropped;
            read += (uint32_t)n;
        }

        (void)addon_sbuf_put(&sb, NULL, 0, true, carry, 0);
        lost_in += carry;

        while ((n = addon_sbuf_get(&sb, out, 1024, &gap, &dropped, &t)) >= 0)
        {
            lost_out += dropped;
        }

        TEST_ASSERT_EQUAL_UINT32(kept, read);
        TEST_ASSERT_EQUAL_UINT64(lost_in, lost_out);
        TEST_ASSERT_EQUAL_UINT64(offered, (uint64_t)kept + lost_in);
        TEST_ASSERT_FALSE(addon_sbuf_pending(&sb));
    }
}

void test_sbuf_txrate(void)
{
    addon_txrate_t r;

    memset(&r, 0, sizeof(r));
    TEST_ASSERT_TRUE(addon_txrate_take(&r, 1000, ADDON_TX_PER_S));
    TEST_ASSERT_FALSE(addon_txrate_take(&r, 1000, 1));
    TEST_ASSERT_FALSE(addon_txrate_take(&r, 1100, 500));  /* 409 back  */
    TEST_ASSERT_TRUE(addon_txrate_take(&r, 1100, 400));
    addon_txrate_give(&r, 100);
    TEST_ASSERT_TRUE(addon_txrate_take(&r, 1100, 109));
    TEST_ASSERT_FALSE(addon_txrate_take(&r, 1100, 1));
    TEST_ASSERT_TRUE(addon_txrate_take(&r, 60000, ADDON_TX_PER_S)); /* cap */
    TEST_ASSERT_FALSE(addon_txrate_take(&r, 60000, 1));
    TEST_ASSERT_FALSE(addon_txrate_take(&r, 50000, 1));   /* time back  */
    addon_txrate_give(&r, 999999);
    TEST_ASSERT_EQUAL_UINT32(ADDON_TX_PER_S, r.tokens);
}

/* ---- two threads -------------------------------------------------------- */

#define MT_BYTES 3000000u

static volatile bool s_mt_done;
static uint64_t s_mt_lost_in;
static uint32_t s_mt_carry;
static uint64_t s_mt_sent;

static uint8_t mt_at(uint32_t i)
{
    return (uint8_t)(i % 251u);
}

static void *mt_writer(void *arg)
{
    static uint8_t chunk[64];
    uint32_t pos = 0;
    uint32_t r = 0x9E3779B9u;

    (void)arg;

    while (pos < MT_BYTES)
    {
        r ^= r << 13;
        r ^= r >> 17;
        r ^= r << 5;

        size_t len = 1 + r % 64;

        for (size_t i = 0; i < len; i++)
        {
            chunk[i] = mt_at(pos + (uint32_t)i);
        }

        size_t n = addon_sbuf_put(&sb, chunk, len, (r & 0x700) == 0,
                                  s_mt_carry, pos);

        s_mt_lost_in += s_mt_carry;
        s_mt_carry = (uint32_t)(len - n);
        pos += (uint32_t)len;

        if ((r & 0xF) == 0)
        {
            sched_yield();
        }
    }

    s_mt_sent = pos;
    __atomic_store_n(&s_mt_done, true, __ATOMIC_RELEASE);
    return NULL;
}

void test_sbuf_threads(void)
{
    static uint8_t buf[ADDON_SERIAL_CHUNK];
    pthread_t w;
    uint64_t got = 0;
    uint64_t lost_out = 0;
    int last = -1;                      /* the last byte read           */
    bool gap;
    uint32_t dropped;
    int64_t t;
    int n;

    addon_sbuf_reset(&sb);
    s_mt_done = false;
    s_mt_lost_in = 0;
    s_mt_carry = 0;
    TEST_ASSERT_EQUAL(0, pthread_create(&w, NULL, mt_writer, NULL));

    for (;;)
    {
        bool done = __atomic_load_n(&s_mt_done, __ATOMIC_ACQUIRE);

        while ((n = addon_sbuf_get(&sb, buf, sizeof(buf), &gap, &dropped,
                                   &t)) >= 0)
        {
            lost_out += dropped;

            for (int i = 0; i < n; i++)
            {
                /* within a delivery: one byte after the other; across a
                   jump, a loss told with it */
                if (last >= 0 && buf[i] != (uint8_t)((last + 1) % 251))
                {
                    TEST_ASSERT_TRUE(i == 0 && dropped > 0);
                }

                last = buf[i];
            }

            got += (uint64_t)n;
        }

        if (done)
        {
            break;
        }

        sched_yield();
    }

    TEST_ASSERT_EQUAL(0, pthread_join(w, NULL));

    /* the last losses ride on a marker */
    (void)addon_sbuf_put(&sb, NULL, 0, true, s_mt_carry, 0);
    s_mt_lost_in += s_mt_carry;

    while ((n = addon_sbuf_get(&sb, buf, sizeof(buf), &gap, &dropped,
                               &t)) >= 0)
    {
        lost_out += dropped;
        got += (uint64_t)n;
    }

    TEST_ASSERT_EQUAL_UINT64(s_mt_lost_in, lost_out);
    TEST_ASSERT_EQUAL_UINT64(s_mt_sent, got + lost_out);
    TEST_ASSERT_TRUE(got > 0);
}
