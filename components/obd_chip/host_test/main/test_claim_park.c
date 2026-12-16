/**
 * @file test_claim_park.c
 * @brief A monitor that gives way (obd_chip_yield.h, 2026-12-15): the
 *        park's MONITOR claim yields to a COMMAND claim; every other
 *        monitor still fails it at once; the chip is kept for the park's
 *        restore; the claim machinery only (the park's own rules are
 *        autopid's, test_park.c there).
 */
#include "obd_chip.h"

#include "unity.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "obd_chip_private.h"

#define T_SHORT pdMS_TO_TICKS(60)

void rq_engine_up(void);

static volatile int       s_step;
static volatile esp_err_t s_cmd_claim;
static volatile uint32_t  s_cmd_wait_ms;

static void command_task(void *arg)
{
    uint32_t ms = (uint32_t)(uintptr_t)arg;
    TickType_t t0 = xTaskGetTickCount();

    s_step = 1;
    s_cmd_claim = obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, pdMS_TO_TICKS(ms));
    s_cmd_wait_ms = (xTaskGetTickCount() - t0) * portTICK_PERIOD_MS;
    s_step = 2;

    if (s_cmd_claim == ESP_OK)
    {
        while (s_step < 3)
        {
            vTaskDelay(pdMS_TO_TICKS(10));
        }

        (void)obd_chip_release();
    }

    s_step = 4;
    vTaskDelete(NULL);
}

static void start_command(uint32_t ms)
{
    s_step = 0;
    s_cmd_claim = ESP_FAIL;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(command_task, "cmd", 4096,
                                          (void *)(uintptr_t)ms, 5, NULL));
}

static void wait_step(int step)
{
    for (int i = 0; i < 500 && s_step < step; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_TRUE(s_step >= step);
}

static void park_takes_the_chip(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim_monitor_yielding(0));
}

/* The park's monitor: a COMMAND claim waits, is counted (the park reads
 * that count and ends its session), and gets the chip once the park has
 * released it AND restored it; not before. */
void test_claim_park_monitor_yields_to_a_command(void)
{
    rq_engine_up();
    park_takes_the_chip();
    TEST_ASSERT_FALSE(obd_chip_command_held());

    start_command(4000);
    wait_step(1);

    for (int i = 0; i < 100 && obd_chip_waiters() == 0; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_EQUAL(1, obd_chip_waiters());
    TEST_ASSERT_EQUAL(1, s_step);          /* still waiting, not refused */

    /* the park lets go: its restore (the poller's own request, the same
       task) goes first; the command stays out until the restore is done */
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    vTaskDelay(pdMS_TO_TICKS(60));
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, T_SHORT));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    TEST_ASSERT_EQUAL(1, s_step);

    obd_chip_monitor_restored();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim);
    TEST_ASSERT_EQUAL(0, obd_chip_waiters());

    /* no re-park while the command claim is held: the poller reads this */
    TEST_ASSERT_TRUE(obd_chip_command_held());
    s_step = 3;
    wait_step(4);

    /* after its release the chip is free and the park may come back; the
       mark went with the monitor it belonged to */
    TEST_ASSERT_FALSE(obd_chip_command_held());
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(2, obd_core_claim_state());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
    obd_chip_monitor_restored();
}

/* Any other monitor (a can.send listen, a test's window, a bridge test) is not
 * marked: a COMMAND claim fails at once, counted by nobody, as before.
 * A mark does not survive the release it belonged to. */
void test_claim_other_monitor_does_not_yield(void)
{
    rq_engine_up();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_MONITOR, 0));

    TickType_t t0 = xTaskGetTickCount();

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_claim(OBD_CHIP_CLAIM_COMMAND,
                                     pdMS_TO_TICKS(2000)));
    TEST_ASSERT_TRUE((xTaskGetTickCount() - t0) * portTICK_PERIOD_MS < 100);
    TEST_ASSERT_EQUAL(0, obd_chip_waiters());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());

    /* the park's monitor, released; then a plain monitor: refused again */
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    obd_chip_monitor_restored();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_MONITOR, 0));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, T_SHORT));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
}

/* A park that never lets go: the command's own wait ends, with the answer
 * a held monitor always gave ("busy"), and is no waiter afterwards. */
void test_claim_park_monitor_held_past_the_wait_is_busy(void)
{
    rq_engine_up();
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_claim(OBD_CHIP_CLAIM_COMMAND,
                                     pdMS_TO_TICKS(120)));
    TEST_ASSERT_EQUAL(0, obd_chip_waiters());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    obd_chip_monitor_restored();
}

/* A park that never says its restore is done cannot keep the chip: the
 * command gets it when OBD_YIELD_RESTORE_MAX_MS has passed (fail-open). */
void test_claim_park_restore_keep_runs_out(void)
{
    rq_engine_up();
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());

    start_command(100); /* kept out, though the chip is free */
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, s_cmd_claim); /* "busy" too */
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
    TEST_ASSERT_FALSE(obd_chip_restore_lapsed());

    start_command(OBD_YIELD_RESTORE_MAX_MS + 2000);
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim);
    TEST_ASSERT_TRUE(s_cmd_wait_ms >= OBD_YIELD_RESTORE_MAX_MS - 400);
    TEST_ASSERT_TRUE(s_cmd_wait_ms < OBD_YIELD_RESTORE_MAX_MS + 1000);

    /* the park's late steps see that the keep is gone and stop */
    TEST_ASSERT_TRUE(obd_chip_restore_lapsed());
    s_step = 3;
    wait_step(4);
    TEST_ASSERT_TRUE(obd_chip_restore_lapsed());
    obd_chip_monitor_restored();
    TEST_ASSERT_FALSE(obd_chip_restore_lapsed());
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
}

/* A COMMAND that arrives right at the park's start (2026-12-15): the park
 * takes the monitor and marks it in one step, so the command is never
 * refused in between. The park starts and ends 60 times with no pause while
 * a command waits for the chip: it is counted, never fails fast, and has the
 * chip when the last restore is done. */
void test_claim_command_at_park_start_is_a_waiter_never_refused(void)
{
    rq_engine_up();
    park_takes_the_chip();
    start_command(4000);
    wait_step(1);

    for (int i = 0; i < 60; i++)
    {
        TEST_ASSERT_EQUAL(1, s_step); /* never refused, never granted */
        TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
        /* a start right behind the end: the command's look may fall in
           between, and must not find the monitor taken and unmarked */
        TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim_monitor_yielding(0));
        vTaskDelay(1);
    }

    TEST_ASSERT_EQUAL(1, obd_chip_waiters());
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    obd_chip_monitor_restored();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim); /* not ESP_ERR_INVALID_STATE */
    s_step = 3;
    wait_step(4);
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
}

/* A third task during the keep (2026-12-15): the park has released and not
 * yet restored; the waiting command stays first in line and a second claim
 * (here a COMMAND, as a job's claim would be) is kept out with "busy". */
static volatile esp_err_t s_third;

static void third_task(void *arg)
{
    (void)arg;
    s_third = obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, pdMS_TO_TICKS(150));
    vTaskDelete(NULL);
}

void test_claim_third_task_is_kept_out_during_the_keep(void)
{
    rq_engine_up();
    park_takes_the_chip();
    start_command(4000);
    wait_step(1);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());

    s_third = ESP_FAIL;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(third_task, "third", 4096, NULL, 5,
                                          NULL));

    for (int i = 0; i < 100 && s_third == ESP_FAIL; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, s_third);
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());

    obd_chip_monitor_restored();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim);
    s_step = 3;
    wait_step(4);
}

/* The park's setup runs in one transaction and turns into the yielding
 * monitor in one step (2026-12-15): a command that waits behind the setup
 * is never refused, and a plain conversion refuses it at once as any
 * monitor does. Without a transaction the conversion is refused. */
void test_claim_txn_to_monitor_in_one_step(void)
{
    rq_engine_up();
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, obd_chip_txn_to_monitor(true));

    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_txn_begin(pdMS_TO_TICKS(500)));
    start_command(4000);
    wait_step(1);

    for (int i = 0; i < 100 && obd_chip_waiters() == 0; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_EQUAL(1, obd_chip_waiters());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_txn_to_monitor(true));
    TEST_ASSERT_EQUAL(2, obd_core_claim_state()); /* MONITOR */
    vTaskDelay(pdMS_TO_TICKS(60));
    TEST_ASSERT_EQUAL(1, s_step);                 /* waiting, not refused */
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    obd_chip_monitor_restored();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim);
    s_step = 3;
    wait_step(4);

    /* not marked: a command that comes now is refused at once */
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_txn_begin(pdMS_TO_TICKS(500)));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_txn_to_monitor(false));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, T_SHORT));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
}
