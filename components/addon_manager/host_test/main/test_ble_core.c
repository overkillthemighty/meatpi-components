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
 * @file test_ble_core.c
 * @brief The report table the NimBLE host task fills and addon_run empties
 *        (latest per address, oldest first, full: dropped), the delivery
 *        rate and the on_state coalescing (2026-12-28).
 */
#include <string.h>

#include "unity.h"

#include "addon_ble.h"

static addon_bq_t q;

static addon_ble_rep_t rep(uint8_t last_octet, int8_t rssi)
{
    addon_ble_rep_t r;

    memset(&r, 0, sizeof(r));
    r.addr[5] = last_octet;
    r.rssi = rssi;
    r.len = 1;
    r.data[0] = (uint8_t)rssi;
    return r;
}

void test_ble_queue_order_and_latest(void)
{
    addon_ble_rep_t a = rep(1, -10);
    addon_ble_rep_t b = rep(2, -20);
    addon_ble_rep_t c = rep(3, -30);
    addon_ble_rep_t out;

    addon_bq_reset(&q);
    TEST_ASSERT_FALSE(addon_bq_pending(&q));
    TEST_ASSERT_FALSE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &a));
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &b));
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &c));
    TEST_ASSERT_TRUE(addon_bq_pending(&q));

    /* the same address again: the latest replaces it, its turn stays */
    a = rep(1, -15);
    TEST_ASSERT_EQUAL(ADDON_BQ_REPLACED, addon_bq_put(&q, &a));

    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(1, out.addr[5]);
    TEST_ASSERT_EQUAL(-15, out.rssi);
    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(2, out.addr[5]);
    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(3, out.addr[5]);
    TEST_ASSERT_FALSE(addon_bq_take(&q, &out));
    TEST_ASSERT_FALSE(addon_bq_pending(&q));

    /* an address that was taken is new again; the address type counts */
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &a));
    a.addr_type = 1;
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &a));
}

void test_ble_queue_full_drops(void)
{
    addon_ble_rep_t out;

    addon_bq_reset(&q);

    for (uint8_t i = 0; i < ADDON_BQ_SLOTS; i++)
    {
        addon_ble_rep_t r = rep(i, -40);

        TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &r));
    }

    addon_ble_rep_t x = rep(99, -40);

    TEST_ASSERT_EQUAL(ADDON_BQ_FULL, addon_bq_put(&q, &x));

    /* an address the table holds is still taken, full or not */
    x = rep(5, -41);
    TEST_ASSERT_EQUAL(ADDON_BQ_REPLACED, addon_bq_put(&q, &x));

    /* one place freed: the new address fits, in the free place, last */
    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(0, out.addr[5]);
    x = rep(99, -40);
    TEST_ASSERT_EQUAL(ADDON_BQ_NEW, addon_bq_put(&q, &x));

    for (uint8_t i = 1; i < ADDON_BQ_SLOTS; i++)
    {
        TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
        TEST_ASSERT_EQUAL(i, out.addr[5]);
    }

    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(99, out.addr[5]);
    TEST_ASSERT_FALSE(addon_bq_pending(&q));
}

void test_ble_queue_order_survives_a_wrap(void)
{
    addon_ble_rep_t out;
    addon_ble_rep_t a = rep(1, -1);
    addon_ble_rep_t b = rep(2, -2);

    addon_bq_reset(&q);
    q.next_seq = 0xFFFFFFFEu;       /* the count is about to wrap */
    (void)addon_bq_put(&q, &a);
    (void)addon_bq_put(&q, &b);
    a = rep(3, -3);
    (void)addon_bq_put(&q, &a);

    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(1, out.addr[5]);
    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(2, out.addr[5]);
    TEST_ASSERT_TRUE(addon_bq_take(&q, &out));
    TEST_ASSERT_EQUAL(3, out.addr[5]);
}

void test_ble_rate_limit(void)
{
    addon_brate_t r;
    int64_t t = 1000;

    memset(&r, 0, sizeof(r));

    /* 10 a second: a full second's worth at first, then one per 100 ms */
    int n = 0;

    while (addon_brate_take(&r, t, 10))
    {
        n++;
    }

    TEST_ASSERT_EQUAL(10, n);
    TEST_ASSERT_EQUAL(100, addon_brate_wait_ms(&r, t, 10));
    TEST_ASSERT_EQUAL(50, addon_brate_wait_ms(&r, t + 50, 10));
    TEST_ASSERT_FALSE(addon_brate_take(&r, t + 99, 10));
    TEST_ASSERT_TRUE(addon_brate_take(&r, t + 100, 10));
    TEST_ASSERT_FALSE(addon_brate_take(&r, t + 100, 10));

    /* a quiet second fills it again, no more than a second's worth */
    t += 60000;
    n = 0;

    while (addon_brate_take(&r, t, 10))
    {
        n++;
    }

    TEST_ASSERT_EQUAL(10, n);
    TEST_ASSERT_EQUAL(0, addon_brate_wait_ms(&r, t + 1000, 10));

    /* over a long run: 5 seconds at 20 a second are 100 reports (plus
       the burst) */
    memset(&r, 0, sizeof(r));
    n = 0;

    for (int ms = 0; ms < 5000; ms++)
    {
        while (addon_brate_take(&r, 100 + ms, 20))
        {
            n++;
        }
    }

    TEST_ASSERT_INT_WITHIN(2, 120, n);
}

void test_ble_rate_bounds(void)
{
    addon_brate_t r;

    /* a rate of 0 is 1, past 20 is 20 */
    memset(&r, 0, sizeof(r));
    TEST_ASSERT_TRUE(addon_brate_take(&r, 5, 0));
    TEST_ASSERT_FALSE(addon_brate_take(&r, 5, 0));
    TEST_ASSERT_EQUAL(1000, addon_brate_wait_ms(&r, 5, 0));

    memset(&r, 0, sizeof(r));

    int n = 0;

    while (addon_brate_take(&r, 5, 1000))
    {
        n++;
    }

    TEST_ASSERT_EQUAL(ADDON_BLE_RATE_MAX, n);

    /* a clock that did not move, or went back, gives nothing */
    TEST_ASSERT_FALSE(addon_brate_take(&r, 5, 20));
    TEST_ASSERT_FALSE(addon_brate_take(&r, 4, 20));
}

void test_ble_state_coalescing(void)
{
    TEST_ASSERT_EQUAL(0, addon_ble_state_wait_ms(0, 5000));     /* never called */
    TEST_ASSERT_EQUAL(100, addon_ble_state_wait_ms(5000, 5000));
    TEST_ASSERT_EQUAL(1, addon_ble_state_wait_ms(5000, 5099));
    TEST_ASSERT_EQUAL(0, addon_ble_state_wait_ms(5000, 5100));
    TEST_ASSERT_EQUAL(0, addon_ble_state_wait_ms(5000, 9000));
    TEST_ASSERT_TRUE(addon_ble_state_wait_ms(5000, 4000) <= 1100);  /* a clock back */
}
