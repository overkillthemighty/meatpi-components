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
 * @file test_claim.c
 * @brief Host suite for usb_acm_claim_core.c: the serial claim's gap and
 *        drop measures, with any chunking of the bytes and any amount the
 *        owner takes.
 */
#include <string.h>

#include "unity.h"

#include "usb_acm_claim_core.h"

void test_claim_gap_marks(void)
{
    usb_acm_gap_t g;

    usb_acm_gap_start(&g, 100, 1000);
    TEST_ASSERT_FALSE(usb_acm_gap_bytes(&g, 1050));     /* 50 ms: no gap  */
    TEST_ASSERT_FALSE(usb_acm_gap_bytes(&g, 1149));     /* 99 ms          */
    TEST_ASSERT_TRUE(usb_acm_gap_bytes(&g, 1249));      /* 100 ms: a gap  */

    /* a quiet line: once per quiet period, and the bytes after it are
       still marked as following a gap */
    TEST_ASSERT_FALSE(usb_acm_gap_quiet(&g, 1300));
    TEST_ASSERT_TRUE(usb_acm_gap_quiet(&g, 1349));
    TEST_ASSERT_FALSE(usb_acm_gap_quiet(&g, 1500));
    TEST_ASSERT_TRUE(usb_acm_gap_bytes(&g, 1600));
    TEST_ASSERT_FALSE(usb_acm_gap_quiet(&g, 1650));
    TEST_ASSERT_TRUE(usb_acm_gap_quiet(&g, 1700));

    /* no gap marking at all */
    usb_acm_gap_start(&g, 0, 0);
    TEST_ASSERT_FALSE(usb_acm_gap_bytes(&g, 100000));
    TEST_ASSERT_FALSE(usb_acm_gap_quiet(&g, 900000));

    /* the first bytes after a start count from the start */
    usb_acm_gap_start(&g, 20, 5000);
    TEST_ASSERT_FALSE(usb_acm_gap_bytes(&g, 5010));
    usb_acm_gap_start(&g, 20, 5000);
    TEST_ASSERT_TRUE(usb_acm_gap_bytes(&g, 5020));

    /* idle_ms clamped */
    usb_acm_gap_start(&g, UINT32_MAX, 0);
    TEST_ASSERT_EQUAL_UINT32(USB_ACM_IDLE_MAX_MS, g.idle_ms);
}

void test_claim_drops_and_poll(void)
{
    usb_acm_gap_t g;

    usb_acm_gap_start(&g, 40, 0);
    usb_acm_gap_taken(&g, 64, 64);
    TEST_ASSERT_EQUAL_UINT32(0, usb_acm_gap_dropped(&g));
    usb_acm_gap_taken(&g, 64, 10);
    usb_acm_gap_taken(&g, 64, 0);
    usb_acm_gap_taken(&g, 5, 9);                        /* took "more"    */
    TEST_ASSERT_EQUAL_UINT32(118, usb_acm_gap_dropped(&g));
    TEST_ASSERT_EQUAL_UINT32(0, usb_acm_gap_dropped(&g));

    g.dropped = UINT32_MAX - 3;                         /* saturates      */
    usb_acm_gap_taken(&g, 64, 0);
    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, usb_acm_gap_dropped(&g));

    TEST_ASSERT_EQUAL_UINT32(10, usb_acm_gap_poll_ms(&g));
    g.idle_ms = 400;
    TEST_ASSERT_EQUAL_UINT32(100, usb_acm_gap_poll_ms(&g));
    g.idle_ms = 60000;
    TEST_ASSERT_EQUAL_UINT32(200, usb_acm_gap_poll_ms(&g));
    g.idle_ms = 0;
    TEST_ASSERT_EQUAL_UINT32(200, usb_acm_gap_poll_ms(&g));
}

static uint32_t s_rand;

static uint32_t rnd(void)
{
    s_rand ^= s_rand << 13;
    s_rand ^= s_rand >> 17;
    s_rand ^= s_rand << 5;
    return s_rand;
}

/* A stream of frames cut into USB chunks at random places, chunks
   arriving with random spacing, the owner taking a random part: every
   byte is either taken or reported dropped exactly once, and a chunk is
   marked a gap exactly when idle_ms of quiet came before it. */
void test_claim_chunk_fuzz(void)
{
    for (uint32_t seed = 1; seed <= 8; seed++)
    {
        usb_acm_gap_t g;
        int64_t t = 1000;
        int64_t last = 1000;
        uint64_t total = 0;
        uint64_t taken = 0;
        uint64_t dropped = 0;
        uint32_t idle = 5 + seed * 7;

        s_rand = 0x9E3779B9u * seed;
        usb_acm_gap_start(&g, idle, t);

        for (int i = 0; i < 20000; i++)
        {
            size_t len = 1 + rnd() % 64;
            uint32_t r = rnd() % 8;
            int64_t step = (r < 5) ? (int64_t)(rnd() % 3)
                                   : (int64_t)(rnd() % (idle * 3));
            size_t take = ((rnd() % 4) == 0) ? rnd() % (len + 1) : len;

            /* the RX task polls quietly in between */
            for (int64_t q = t + 1; q < t + step; q += 1 + (int64_t)(rnd() % 30))
            {
                bool told = usb_acm_gap_quiet(&g, q);

                if (told)
                {
                    TEST_ASSERT_TRUE(q - last >= (int64_t)idle);
                    dropped += usb_acm_gap_dropped(&g);
                }
            }

            t += step;
            bool gap = usb_acm_gap_bytes(&g, t);

            TEST_ASSERT_EQUAL(t - last >= (int64_t)idle, gap);
            dropped += usb_acm_gap_dropped(&g);
            usb_acm_gap_taken(&g, len, take);
            last = t;
            total += len;
            taken += take;
        }

        dropped += usb_acm_gap_dropped(&g);
        TEST_ASSERT_EQUAL_UINT64(total, taken + dropped);
    }
}

/* a vid:pid claim takes only that device, bound; 0:0 takes any, or none */
void test_claim_ids(void)
{
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0xea60, 0, 0));
    TEST_ASSERT_TRUE(usb_acm_ids_ok(false, 0, 0, 0, 0));
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0xea60, 0x10c4, 0xea60));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x10c4, 0xea61, 0x10c4, 0xea60));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x10c5, 0xea60, 0x10c4, 0xea60));
    /* the IDs of a device gone (still set) never pass */
    TEST_ASSERT_FALSE(usb_acm_ids_ok(false, 0x10c4, 0xea60, 0x10c4, 0xea60));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x303a, 0x1001, 0x10c4, 0));
}

/* 2026-12-30: the claim keeps the VID:PID it asked for and the same rule
   (usb_acm_ids_ok) is asked of every device bound later: attached() of the
   owner, its bytes, its writes and its line() */
void test_claim_ids_after_swap(void)
{
    const uint16_t wv = 0x10c4;
    const uint16_t wp = 0xea60;

    /* the claimed device is there: owner served */
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0xea60, wv, wp));
    /* swapped for another chip: attached() skipped, bytes not the owner's,
       writes and line() refused */
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x303a, 0x1001, wv, wp));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x10c4, 0xea70, wv, wp));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x0000, 0x0000, wv, wp));
    /* gone: nothing to write to */
    TEST_ASSERT_FALSE(usb_acm_ids_ok(false, 0x10c4, 0xea60, wv, wp));
    /* the claimed one comes back: served again */
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0xea60, wv, wp));

    /* a claim of any device (0:0) follows every swap */
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x303a, 0x1001, 0, 0));
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0xea60, 0, 0));

    /* a zero half is a real id: VID 0x10c4, PID 0 is not 0x10c4:0xea60 */
    TEST_ASSERT_TRUE(usb_acm_ids_ok(true, 0x10c4, 0x0000, 0x10c4, 0));
    TEST_ASSERT_FALSE(usb_acm_ids_ok(true, 0x10c4, 0xea60, 0x10c4, 0));
}
