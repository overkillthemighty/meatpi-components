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
 * @file test_claim_wait.c
 * @brief The arithmetic of a claim's wait (2026-12-30, obd_chip_wait.h):
 *        portMAX_DELAY is for ever, no overflow of ticks times the period,
 *        the deadline compares elapsed ticks (wrap-safe); and the claim
 *        loop itself waits for ever for a holder that lets go late.
 */
#include "obd_chip.h"

#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "obd_chip_private.h"
#include "obd_chip_wait.h"

void rq_engine_up(void);

void test_wait_ticks_to_ms(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, obd_ticks_to_ms(0));
    TEST_ASSERT_EQUAL_UINT32(10 * portTICK_PERIOD_MS, obd_ticks_to_ms(10));
    TEST_ASSERT_EQUAL_UINT32(OBD_WAIT_FOREVER_MS, obd_ticks_to_ms(portMAX_DELAY));

    /* one short of for ever is a long wait, not for ever and not wrapped */
    TickType_t big = (TickType_t)(portMAX_DELAY - 1);

    TEST_ASSERT_TRUE(obd_ticks_to_ms(big) >= 0x7FFFFFFFu);
    TEST_ASSERT_TRUE(obd_ticks_to_ms(big) != OBD_WAIT_FOREVER_MS);
}

void test_wait_ms_to_span(void)
{
    TEST_ASSERT_EQUAL_UINT32(0, obd_ms_to_span(0));
    TEST_ASSERT_EQUAL_UINT32(pdMS_TO_TICKS(500), obd_ms_to_span(500));
    /* never past half the counter: the elapsed compare stays valid */
    TEST_ASSERT_TRUE(obd_ms_to_span(OBD_WAIT_FOREVER_MS) <= portMAX_DELAY / 2);
    TEST_ASSERT_TRUE(obd_ms_to_span(OBD_WAIT_FOREVER_MS - 1) <= portMAX_DELAY / 2);
}

void test_wait_over_is_wrap_safe(void)
{
    /* plain */
    TEST_ASSERT_FALSE(obd_wait_over(1000, 1000, 50));
    TEST_ASSERT_FALSE(obd_wait_over(1000, 1049, 50));
    TEST_ASSERT_TRUE(obd_wait_over(1000, 1050, 50));
    TEST_ASSERT_TRUE(obd_wait_over(1000, 5000, 50));
    TEST_ASSERT_TRUE(obd_wait_over(1000, 1000, 0));     /* no wait: over */

    /* the counter wraps inside the wait: 100 ticks before the top, a wait
       of 200 ticks; the old `now >= start + span` was true at once because
       start + span wrapped to 99 */
    TickType_t start = (TickType_t)(portMAX_DELAY - 99);

    TEST_ASSERT_FALSE(obd_wait_over(start, start, 200));
    TEST_ASSERT_FALSE(obd_wait_over(start, portMAX_DELAY, 200));
    TEST_ASSERT_FALSE(obd_wait_over(start, 50, 200));        /* after the wrap */
    TEST_ASSERT_FALSE(obd_wait_over(start, 99, 200));
    TEST_ASSERT_TRUE(obd_wait_over(start, 100, 200));
    TEST_ASSERT_TRUE(obd_wait_over(start, 150, 200));
}

static volatile int       s_step;
static volatile esp_err_t s_claim_result;
static volatile uint32_t  s_waited_ms;

static void forever_task(void *arg)
{
    (void)arg;
    TickType_t t0 = xTaskGetTickCount();

    s_step = 1;
    s_claim_result = obd_chip_claim_monitor_yielding(portMAX_DELAY);
    s_waited_ms = (xTaskGetTickCount() - t0) * portTICK_PERIOD_MS;
    s_step = 2;

    if (s_claim_result == ESP_OK)
    {
        (void)obd_chip_release();
    }

    s_step = 3;
    vTaskDelete(NULL);
}

/* the chip is held; a monitor claim of portMAX_DELAY waits (it used to give
   up at the first look), and has the chip when the holder lets go */
void test_wait_forever_waits_for_the_holder(void)
{
    rq_engine_up();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, 0));

    s_step = 0;
    s_claim_result = ESP_FAIL;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(forever_task, "forever", 4096, NULL,
                                          5, NULL));

    for (int i = 0; i < 100 && s_step < 1; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    vTaskDelay(pdMS_TO_TICKS(300));
    TEST_ASSERT_EQUAL(1, s_step);                   /* still waiting */
    (void)obd_chip_release();

    for (int i = 0; i < 100 && s_step < 3; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_EQUAL(3, s_step);
    TEST_ASSERT_EQUAL(ESP_OK, s_claim_result);
    TEST_ASSERT_TRUE(s_waited_ms >= 250);
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
}
