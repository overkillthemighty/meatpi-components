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
 * @file test_core.c
 * @brief The PSRAM meter, the CPU window, the crash limit, the event-key
 *        pool and the timer wheel.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"

void test_mem_meter(void)
{
    addon_mem_t m = { .cap = 1000, .enforce = false };

    /* the VM's own creation is never refused */
    TEST_ASSERT_TRUE(addon_mem_admit(&m, 5000));
    addon_mem_account(&m, 0, 1200);
    TEST_ASSERT_EQUAL(1200, m.used);
    TEST_ASSERT_EQUAL(0, m.refused);

    m.enforce = true;
    TEST_ASSERT_FALSE(addon_mem_admit(&m, 1));
    TEST_ASSERT_EQUAL(1, m.refused);

    addon_mem_account(&m, 800, 0);
    TEST_ASSERT_EQUAL(400, m.used);
    TEST_ASSERT_TRUE(addon_mem_admit(&m, 600));     /* up to the cap */
    TEST_ASSERT_FALSE(addon_mem_admit(&m, 601));
    TEST_ASSERT_EQUAL(2, m.refused);

    addon_mem_account(&m, 100, 300);                /* a realloc */
    TEST_ASSERT_EQUAL(600, m.used);
    TEST_ASSERT_EQUAL(1200, m.peak);

    addon_mem_account(&m, 5000, 0);                 /* never below 0 */
    TEST_ASSERT_EQUAL(0, m.used);
}

void test_cpu_limits_and_window(void)
{
    addon_cpu_limits_t low = addon_cpu_limits(ADDON_CPU_LOW);
    addon_cpu_limits_t normal = addon_cpu_limits(ADDON_CPU_NORMAL);
    addon_cpu_t c;

    TEST_ASSERT_EQUAL(50, low.cb_limit_ms);
    TEST_ASSERT_EQUAL(50, low.duty_permille);
    TEST_ASSERT_EQUAL(200, normal.cb_limit_ms);
    TEST_ASSERT_EQUAL(200, normal.duty_permille);

    memset(&c, 0, sizeof(c));
    TEST_ASSERT_EQUAL(0, addon_cpu_duty(&c, 5000));

    /* 10 ms every second: 1 % */
    for (int i = 1; i <= 10; i++)
    {
        TEST_ASSERT_FALSE(addon_cpu_charge(&c, 1000 * i, 10000, 50));
    }

    TEST_ASSERT_EQUAL(11, addon_cpu_duty(&c, 10000)); /* 100 ms in 9 s */
    TEST_ASSERT_FALSE(addon_cpu_charge(&c, 11000, 10000, 50));
    TEST_ASSERT_EQUAL(10, addon_cpu_duty(&c, 11000)); /* the full window */

    /* a burst passes 5 % at once, before the window ends */
    TEST_ASSERT_FALSE(addon_cpu_charge(&c, 11500, 480000, 50));
    TEST_ASSERT_TRUE(addon_cpu_charge(&c, 11600, 20000, 50));

    /* a window without charges still reports its share */
    TEST_ASSERT_EQUAL(25, addon_cpu_duty(&c, 31000));
}

void test_cpu_busy_own_time(void)
{
    /* no own run time known: the wall time less the I/O waits credited */
    TEST_ASSERT_EQUAL(30000, addon_cpu_busy(50000, 20000, 20000, -1));
    TEST_ASSERT_EQUAL(0, addon_cpu_busy(10000, 20000, 20000, -1));

    /* other tasks had the processor for 40 of the 50 ms: 10 ms charged */
    TEST_ASSERT_EQUAL(10000, addon_cpu_busy(50000, 0, 0, 10000));

    /* blocked on I/O: the run time leaves the wait out already, and the
       credit is not taken off it again */
    TEST_ASSERT_EQUAL(30000, addon_cpu_busy(50000, 20000, 20000, 30000));

    /* waits past the credit are charged: 600 ms of waits, 500 credited,
       5 ms of run time: 105 ms */
    TEST_ASSERT_EQUAL(105000, addon_cpu_busy(605000, 500000, 600000, 5000));

    /* the same, and 195 ms taken by other tasks: still 105 ms */
    TEST_ASSERT_EQUAL(105000, addon_cpu_busy(800000, 500000, 600000, 5000));

    /* never more than the wall time less the credited waits */
    TEST_ASSERT_EQUAL(30000, addon_cpu_busy(50000, 20000, 20000, 45000));
    TEST_ASSERT_EQUAL(0, addon_cpu_busy(50000, 0, 0, 0));
    TEST_ASSERT_EQUAL(UINT32_MAX, addon_cpu_busy(INT64_MAX / 2, 0, 0, -1));
}

void test_deadline_more(void)
{
    const int64_t g = ADDON_PREEMPT_GRACE_US;

    /* a 50 ms limit, all of it used: stop */
    TEST_ASSERT_EQUAL(0, addon_deadline_more(50000, 50000, 0, 50000, g));
    TEST_ASSERT_EQUAL(0, addon_deadline_more(50000, 60000, 0, 51000, g));

    /* 30 ms of the 50 taken by other tasks: 30 ms more */
    TEST_ASSERT_EQUAL(30000, addon_deadline_more(50000, 50000, 0, 20000, g));

    /* but at most the grace past the limit and the I/O waits */
    TEST_ASSERT_EQUAL(2000000, g);
    TEST_ASSERT_EQUAL(10000, addon_deadline_more(50000, 50000 + g - 10000, 0,
                                                 1000, g));
    TEST_ASSERT_EQUAL(0, addon_deadline_more(50000, 50000 + g, 0, 1000, g));
    TEST_ASSERT_EQUAL(30000, addon_deadline_more(50000, 50000 + g, 30000,
                                                 1000, g));
    TEST_ASSERT_EQUAL(0, addon_deadline_more(50000, 80000 + g, 30000, 1000, g));

    /* a Wi-Fi change held the processor 300 ms (2026-12-28): 200 ms
       limit, 40 ms of its own: it goes on, with its 160 ms left */
    TEST_ASSERT_EQUAL(160000, addon_deadline_more(200000, 500000, 0, 40000,
                                                  g));

    /* no grace (a main file): stopped at its limit plus its I/O waits */
    TEST_ASSERT_EQUAL(0, addon_deadline_more(2000000, 2000000, 0, 10000, 0));
    TEST_ASSERT_EQUAL(0, addon_deadline_more(2000000, 2500000, 500000, 10000, 0));
}

void test_crash_limit(void)
{
    addon_crashes_t c;

    memset(&c, 0, sizeof(c));
    TEST_ASSERT_FALSE(addon_crash_record(&c, 1000));
    TEST_ASSERT_FALSE(addon_crash_record(&c, 2000));
    TEST_ASSERT_TRUE(addon_crash_record(&c, 3000));
    TEST_ASSERT_EQUAL(3, c.total);

    /* three crashes, spread over more than 10 minutes: not disabled */
    memset(&c, 0, sizeof(c));
    TEST_ASSERT_FALSE(addon_crash_record(&c, 0));
    TEST_ASSERT_FALSE(addon_crash_record(&c, 300000));
    TEST_ASSERT_FALSE(addon_crash_record(&c, 600001));
    /* the oldest of the last three is 300000: 600 s later is the edge */
    TEST_ASSERT_TRUE(addon_crash_record(&c, 900000));
    TEST_ASSERT_EQUAL(4, c.total);
    TEST_ASSERT_EQUAL(3, c.n);
}

void test_key_pool(void)
{
    static addon_keys_t pool;
    char key[16];

    memset(&pool, 0, sizeof(pool));

    const char *a = addon_key_intern(&pool, "speed", 0);

    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_PTR(a, addon_key_intern(&pool, "speed", 0));
    TEST_ASSERT_EQUAL_PTR(a, addon_key_intern(&pool, "speed", 5)); /* shared */
    TEST_ASSERT_EQUAL_STRING("speed", a);
    TEST_ASSERT_NULL(addon_key_intern(&pool, "Speed", 0));
    TEST_ASSERT_NULL(addon_key_intern(&pool, "a.b", 0));
    TEST_ASSERT_NULL(addon_key_intern(&pool, "", 0));
    TEST_ASSERT_NULL(addon_key_intern(&pool, "0123456789abcdef", 0));
    TEST_ASSERT_NOT_NULL(addon_key_intern(&pool, "0123456789abcde", 0));

    /* add-on 0 brought 2; 14 more, then no room for it */
    for (int i = 0; i < ADDON_KEYS_PER_ADDON - 2; i++)
    {
        snprintf(key, sizeof(key), "a%d", i);
        TEST_ASSERT_NOT_NULL(addon_key_intern(&pool, key, 0));
    }

    TEST_ASSERT_NULL(addon_key_intern(&pool, "one_more", 0));
    TEST_ASSERT_NOT_NULL(addon_key_intern(&pool, "a3", 0)); /* known */

    /* the others still bring theirs, up to the pool's size */
    for (int o = 1; pool.n < ADDON_KEYS_MAX; o++)
    {
        for (int i = 0; i < ADDON_KEYS_PER_ADDON && pool.n < ADDON_KEYS_MAX;
             i++)
        {
            snprintf(key, sizeof(key), "k%d_%d", o, i);
            TEST_ASSERT_NOT_NULL(addon_key_intern(&pool, key, (uint8_t)o));
        }
    }

    TEST_ASSERT_NULL(addon_key_intern(&pool, "late", 99));
    TEST_ASSERT_EQUAL_PTR(a, addon_key_intern(&pool, "speed", 99)); /* kept */
}

void test_emit_rate(void)
{
    addon_rate_t r;
    int sent = 0;

    memset(&r, 0, sizeof(r));

    /* a burst of 20, then nothing in the same millisecond */
    for (int i = 0; i < 30; i++)
    {
        sent += addon_rate_take(&r, 1000) ? 1 : 0;
    }

    TEST_ASSERT_EQUAL(ADDON_EMIT_BURST, sent);
    TEST_ASSERT_FALSE(addon_rate_take(&r, 1099));     /* 0.99 of a token */
    TEST_ASSERT_TRUE(addon_rate_take(&r, 1100));      /* one more */
    TEST_ASSERT_FALSE(addon_rate_take(&r, 1100));

    /* 10 a second keep going */
    sent = 0;

    for (int i = 1; i <= 100; i++)
    {
        sent += addon_rate_take(&r, 1100 + 100 * i) ? 1 : 0;
    }

    TEST_ASSERT_EQUAL(100, sent);

    /* a long quiet time fills up to the burst only */
    sent = 0;

    for (int i = 0; i < 30; i++)
    {
        sent += addon_rate_take(&r, 999999) ? 1 : 0;
    }

    TEST_ASSERT_EQUAL(ADDON_EMIT_BURST, sent);
}

void test_timers_order_and_ties(void)
{
    static addon_timers_t w;
    addon_timer_t t;
    int64_t due;

    addon_timers_init(&w);
    TEST_ASSERT_FALSE(addon_timers_next(&w, &due));

    uint32_t a = addon_timers_add(&w, 0, 300, 0);
    uint32_t b = addon_timers_add(&w, 1, 100, 0);
    uint32_t c = addon_timers_add(&w, 2, 300, 0);   /* same time as a */

    TEST_ASSERT_TRUE(a != 0 && b != 0 && c != 0);
    TEST_ASSERT_TRUE(addon_timers_next(&w, &due));
    TEST_ASSERT_EQUAL(100, due);
    TEST_ASSERT_FALSE(addon_timers_pop_due(&w, 99, &t));
    TEST_ASSERT_TRUE(addon_timers_pop_due(&w, 400, &t));
    TEST_ASSERT_EQUAL(b, t.id);
    TEST_ASSERT_TRUE(addon_timers_pop_due(&w, 400, &t));
    TEST_ASSERT_EQUAL(a, t.id);                      /* added first */
    TEST_ASSERT_TRUE(addon_timers_pop_due(&w, 400, &t));
    TEST_ASSERT_EQUAL(c, t.id);
    TEST_ASSERT_EQUAL(2, t.slot);
    TEST_ASSERT_FALSE(addon_timers_pop_due(&w, 400, &t));
    TEST_ASSERT_EQUAL(0, w.n);
}

void test_timers_periodic(void)
{
    static addon_timers_t w;
    addon_timer_t t;
    int64_t due;

    addon_timers_init(&w);

    uint32_t id = addon_timers_add(&w, 3, 1000, 1000);

    TEST_ASSERT_TRUE(addon_timers_pop_due(&w, 1005, &t));
    TEST_ASSERT_EQUAL(id, t.id);
    TEST_ASSERT_TRUE(addon_timers_next(&w, &due));
    TEST_ASSERT_EQUAL(2000, due);                    /* on its own beat */

    /* five periods late: one call, then a period from now */
    TEST_ASSERT_TRUE(addon_timers_pop_due(&w, 7500, &t));
    TEST_ASSERT_FALSE(addon_timers_pop_due(&w, 7500, &t));
    TEST_ASSERT_TRUE(addon_timers_next(&w, &due));
    TEST_ASSERT_EQUAL(8500, due);

    /* cancelled while due: gone */
    TEST_ASSERT_TRUE(addon_timers_cancel(&w, 3, id));
    TEST_ASSERT_FALSE(addon_timers_pop_due(&w, 99999, &t));
}

void test_timers_cancel_and_limits(void)
{
    static addon_timers_t w;

    addon_timers_init(&w);

    uint32_t mine = addon_timers_add(&w, 1, 10, 0);

    TEST_ASSERT_FALSE(addon_timers_cancel(&w, 2, mine));  /* not its own */
    TEST_ASSERT_TRUE(addon_timers_cancel(&w, 1, mine));
    TEST_ASSERT_FALSE(addon_timers_cancel(&w, 1, mine));

    for (int i = 0; i < ADDON_TIMERS_PER_ADDON; i++)
    {
        TEST_ASSERT_NOT_EQUAL(0, addon_timers_add(&w, 1, 10 * i, 0));
    }

    TEST_ASSERT_EQUAL(0, addon_timers_add(&w, 1, 5, 0));  /* its share */
    TEST_ASSERT_EQUAL(ADDON_TIMERS_PER_ADDON, addon_timers_count_slot(&w, 1));

    /* the seven others take their 16 each: the wheel is full */
    static const uint8_t OTHERS[] = { 0, 2, 3, 4, 5, 6, 7 };

    for (int i = 0; i < ADDON_TIMERS_MAX - ADDON_TIMERS_PER_ADDON; i++)
    {
        TEST_ASSERT_NOT_EQUAL(0, addon_timers_add(&w, OTHERS[i % 7], 7, 0));
    }

    TEST_ASSERT_EQUAL(0, addon_timers_add(&w, 8, 5, 0));  /* the wheel */
    TEST_ASSERT_EQUAL(ADDON_TIMERS_PER_ADDON,
                      addon_timers_cancel_slot(&w, 1));
    TEST_ASSERT_EQUAL(0, addon_timers_count_slot(&w, 1));
    TEST_ASSERT_EQUAL(ADDON_TIMERS_MAX - ADDON_TIMERS_PER_ADDON, w.n);

    /* still sorted after the removals */
    for (size_t i = 1; i < w.n; i++)
    {
        TEST_ASSERT_TRUE(w.t[i - 1].due_ms <= w.t[i].due_ms);
    }
}

void test_timers_ids(void)
{
    static addon_timers_t w;

    addon_timers_init(&w);
    w.last_id = UINT32_MAX - 1;

    uint32_t a = addon_timers_add(&w, 0, 1, 0);
    uint32_t b = addon_timers_add(&w, 0, 1, 0);      /* wraps past 0 */

    TEST_ASSERT_EQUAL_UINT32(UINT32_MAX, a);
    TEST_ASSERT_EQUAL_UINT32(1, b);

    w.last_id = 0;                                   /* 1 is in use */
    TEST_ASSERT_EQUAL_UINT32(2, addon_timers_add(&w, 0, 1, 0));
}
