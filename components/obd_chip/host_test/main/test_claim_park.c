/**
 * @file test_claim_park.c
 * @brief A monitor that gives way (obd_chip_yield.h, 2026-12-15): the
 *        park's MONITOR claim yields to a COMMAND claim; every other
 *        monitor still fails it at once; a monitor's end is a hold of the
 *        park's task (its restore); the claim machinery only (the park's own
 *        rules are autopid's, test_park*.c there).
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
 * ended it AND finished its restore; not before. The restore is the park's
 * own hold: its requests nest in it. */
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

    /* the monitor ends into the park's restore: its own requests go first
       (nested), the command stays out until the restore ends */
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());
    vTaskDelay(pdMS_TO_TICKS(60));
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, T_SHORT));
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
    TEST_ASSERT_EQUAL(1, s_step);

    obd_chip_txn_end();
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
}

/* Any other monitor (a can.send listen, a test's window, a bridge test) is
 * not marked: a COMMAND claim fails at once, counted by nobody, as before,
 * and the monitor cannot be turned into the park's restore. The mark does
 * not survive a release (nor a restore) into the next claim. */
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
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, obd_chip_monitor_to_txn());
    TEST_ASSERT_EQUAL(2, obd_core_claim_state());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());

    /* the park's monitor, ended through its restore; then a plain monitor:
       refused again, and no stale mark lets it become a restore */
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());
    obd_chip_txn_end();
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_claim(OBD_CHIP_CLAIM_MONITOR, 0));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, T_SHORT));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, obd_chip_monitor_to_txn());
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());

    /* the park's monitor that is released plainly leaves nothing behind */
    park_takes_the_chip();
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_release());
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
}

/* During the restore (2026-12-15) every other claim is kept out and, at its
 * deadline, answers "busy" like the held monitor did: the waiting command
 * stays first in line, a third claim (a job's, a second command) is refused
 * with the same code. After the restore the chip is everybody's. */
static volatile esp_err_t s_third;

static void third_task(void *arg)
{
    (void)arg;
    s_third = obd_chip_claim(OBD_CHIP_CLAIM_COMMAND, pdMS_TO_TICKS(150));
    vTaskDelete(NULL);
}

void test_claim_third_task_is_kept_out_during_the_restore(void)
{
    rq_engine_up();
    park_takes_the_chip();
    start_command(4000);
    wait_step(1);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());

    s_third = ESP_FAIL;
    TEST_ASSERT_EQUAL(pdPASS, xTaskCreate(third_task, "third", 4096, NULL, 5,
                                          NULL));

    for (int i = 0; i < 100 && s_third == ESP_FAIL; i++)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, s_third);
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(1, obd_core_claim_state()); /* COMMAND: the restore */

    obd_chip_txn_end();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim);
    s_step = 3;
    wait_step(4);
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
}

/* A COMMAND that arrives right at the park's start or end (2026-12-15):
 * every change of the chip's hands is one step (claim and mark; monitor to
 * restore; setup hold to monitor), so a command that waits is counted, never
 * refused and never let in between. The park starts and ends 60 times with
 * no pause while a command waits; the last restore ends and it has the
 * chip. */
void test_claim_command_at_park_start_is_a_waiter_never_refused(void)
{
    rq_engine_up();
    park_takes_the_chip();
    start_command(4000);
    wait_step(1);

    for (int i = 0; i < 60; i++)
    {
        TEST_ASSERT_EQUAL(1, s_step); /* never refused, never granted */
        TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());
        /* the next session's setup is the same hold: monitor again */
        TEST_ASSERT_EQUAL(ESP_OK, obd_chip_txn_to_monitor(true));
        vTaskDelay(1);
    }

    TEST_ASSERT_EQUAL(1, obd_chip_waiters());
    TEST_ASSERT_EQUAL(1, s_step);
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());
    obd_chip_txn_end();
    wait_step(2);
    TEST_ASSERT_EQUAL(ESP_OK, s_cmd_claim); /* not ESP_ERR_INVALID_STATE */
    s_step = 3;
    wait_step(4);
    TEST_ASSERT_EQUAL(0, obd_core_claim_state());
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
    TEST_ASSERT_EQUAL(ESP_OK, obd_chip_monitor_to_txn());
    obd_chip_txn_end();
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
