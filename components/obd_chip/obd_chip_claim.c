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
 * @file obd_chip_claim.c
 * @brief The claim model (task §5): COMMAND / MONITOR / EXCLUSIVE arbitration
 *        of the chip's users, and the multi-command transaction hold. Split
 *        out of obd_chip.c 2026-10-28 (700-line rule); the registry and the
 *        fan-out stay there.
 *
 * Claims: obd_chip_request() claims COMMAND for one transaction; a bridge
 * running a monitor command claims MONITOR (a COMMAND then fails fast:
 * v1 policy "manual"); the firmware update claims EXCLUSIVE (fan-out
 * pauses, send() rejects). A transaction (obd_chip_txn_begin) is the task
 * that owns the COMMAND claim across several requests: a request from THAT
 * task neither claims nor releases. A transaction whose end() never ran
 * cannot brick the chip: the COMMAND claim is stolen after the max hold
 * (fail-open, like obd_gate's expiry).
 *
 * A claim is polled, not queued: a waiter gets the chip when it finds it
 * free at one of its 10 ms looks, so a holder that claims and releases in a
 * tight loop keeps a waiter out for as long as the loop runs. Whoever must
 * be first takes the claim before the others can ask. The EXCLUSIVE holder
 * A task that waits is counted (obd_chip_waiters, 2026-11-21): a requester
 * that claims without a pause reads the count and leaves a gap (AutoPID). The EXCLUSIVE holder
 * may claim again (2026-11-11): the bring-up task takes EXCLUSIVE before it
 * opens the bring-up gate, and the start-up firmware check it then runs
 * claims as every caller of the update engine does. One release ends it.
 *
 * The reservation (2026-11-21, issue #1075): the user's firmware update keeps
 * the chip for its task from before its claim until the chip is up again.
 * Everybody else is refused at once meanwhile (ESP_ERR_INVALID_STATE, what a
 * held EXCLUSIVE answers), so the update gets the chip when the holder of
 * the moment lets go, and nobody talks to a chip that restarts behind the
 * write. A holder inside its transaction still ends it: its nested requests
 * are granted as before.
 */
#include "obd_chip.h"

#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "obd_chip_private.h"
#include "obd_chip_yield.h"
#include "obd_chip_wait.h"

static const char *TAG = "obd_chip";

typedef enum
{
    CLAIM_NONE = 0,
    CLAIM_COMMAND,
    CLAIM_MONITOR,
    CLAIM_EXCLUSIVE,
} claim_state_t;

#define OBD_TXN_MAX_US (12 * 1000 * 1000) /* > worst UDS transaction */

static portMUX_TYPE s_claim_lock = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */
static volatile claim_state_t s_claim = CLAIM_NONE;
static TaskHandle_t s_txn_task;
static int64_t      s_txn_start_us;
static TaskHandle_t s_excl_task; /* the EXCLUSIVE holder, NULL without one */
static TaskHandle_t s_reserved;  /* the chip is kept for this task, or NULL */
static volatile uint8_t s_waiters; /* tasks inside a claim's wait right now */
/* a monitor that gives way (obd_chip_yield.h, 2026-12-15): the held MONITOR
   is the park's; its end becomes a transaction of the same task (the
   restore), so nothing comes in until that ends. All under the claim lock. */
static bool         s_monitor_yields;
static bool         s_txn_restore; /* the held transaction is such a restore */

/** Book a granted claim (the claim lock held). */
static void claim_take(int type, TaskHandle_t self, bool yields)
{
    s_claim = (claim_state_t)type;
    s_monitor_yields = yields && type == CLAIM_MONITOR; /* 2026-12-15 */
    s_txn_restore = false;
    s_excl_task = (type == CLAIM_EXCLUSIVE) ? self : NULL;
}

/* the claim loop; @p yields marks a granted MONITOR as the park's, in the
   same step that takes it (obd_chip_claim_monitor_yielding) */
static esp_err_t claim_wait(int type, uint32_t timeout_ms, bool yields)
{
    /* 2026-12-30: elapsed ticks, not an absolute deadline (a wrap of the tick
       counter), and portMAX_DELAY waits for ever (obd_chip_wait.h) */
    TickType_t start = xTaskGetTickCount();
    TickType_t span = obd_ms_to_span(timeout_ms);
    bool forever = (timeout_ms == OBD_WAIT_FOREVER_MS);
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    esp_err_t result;
    bool waiting = false;

    while (true)
    {
        bool granted = false;
        bool monitor_blocks = false;
        bool yielding = false;
        bool restoring = false;
        bool kept_out = false;

        portENTER_CRITICAL(&s_claim_lock);

        /* a request from the transaction owner already holds the claim */
        if (type == CLAIM_COMMAND && s_txn_task != NULL &&
            s_txn_task == self)
        {
            granted = true;
        }
        /* kept for a firmware update: only its task gets the chip */
        else if (s_reserved != NULL && s_reserved != self)
        {
            kept_out = true;
        }
        /* a transaction whose end() never ran can't brick the chip: steal
           the COMMAND claim after the max hold (fail-open, like obd_gate) */
        else if (s_claim == CLAIM_COMMAND && s_txn_task != NULL &&
                 (esp_timer_get_time() - s_txn_start_us) > OBD_TXN_MAX_US)
        {
            s_txn_task = NULL;
            claim_take(type, self, yields);
            granted = true;
        }
        else if (s_claim == CLAIM_NONE)
        {
            claim_take(type, self, yields);
            granted = true;
        }
        /* the EXCLUSIVE holder claiming again already has the chip */
        else if (type == CLAIM_EXCLUSIVE && s_claim == CLAIM_EXCLUSIVE &&
                 s_excl_task == self)
        {
            granted = true;
        }
        else if (s_claim == CLAIM_MONITOR && type == CLAIM_COMMAND)
        {
            /* the park's monitor gives way: wait, counted below, until its
               holder has seen the count and let go (2026-12-15); any other
               monitor fails the command at once */
            yielding = s_monitor_yields;
            monitor_blocks = !yielding;
        }
        /* the park's restore after its monitor (monitor_to_txn): the claim
           waits for it as for any hold, and says "busy" at its deadline */
        else if (s_claim == CLAIM_COMMAND && s_txn_restore)
        {
            restoring = true;
        }

        portEXIT_CRITICAL(&s_claim_lock);

        if (granted)
        {
            result = ESP_OK;
            break;
        }

        /* v1 policy "manual": a held MONITOR is never auto-interrupted,
           commands fail fast so callers can surface "bus busy" (task §5);
           a chip kept for a firmware update answers the same way */
        if (monitor_blocks || kept_out)
        {
            result = ESP_ERR_INVALID_STATE;
            break;
        }

        if (!forever && obd_wait_over(start, xTaskGetTickCount(), span))
        {
            /* "busy" for every wait that ended on the park (2026-12-15):
               its monitor still held, or its restore under way */
            if (yielding || restoring)
            {
                ESP_LOGI(TAG, "claim: busy, %s",
                         yielding ? "the park's monitor is still held"
                                  : "the park's restore is under way");
            }

            result = (s_claim == CLAIM_EXCLUSIVE || yielding || restoring)
                         ? ESP_ERR_INVALID_STATE
                         : ESP_ERR_TIMEOUT;
            break;
        }

        /* counted from its first look that found the chip taken */
        if (!waiting)
        {
            waiting = true;
            portENTER_CRITICAL(&s_claim_lock);
            s_waiters++;
            portEXIT_CRITICAL(&s_claim_lock);
        }

        vTaskDelay(pdMS_TO_TICKS(10));
    }

    if (waiting)
    {
        portENTER_CRITICAL(&s_claim_lock);
        s_waiters--;
        portEXIT_CRITICAL(&s_claim_lock);
    }

    return result;
}

esp_err_t obd_core_claim(int type, uint32_t timeout_ms)
{
    return claim_wait(type, timeout_ms, false);
}

uint8_t obd_chip_waiters(void)
{
    return s_waiters;
}

void obd_core_release(void)
{
    portENTER_CRITICAL(&s_claim_lock);

    /* a nested request inside a held transaction does NOT release: the
       transaction owns the claim until obd_chip_txn_end() */
    if (s_txn_task == NULL || s_txn_task != xTaskGetCurrentTaskHandle())
    {
        s_monitor_yields = false;
        s_claim = CLAIM_NONE;
        s_excl_task = NULL;
    }

    portEXIT_CRITICAL(&s_claim_lock);
}

bool obd_core_exclusive_held(void)
{
    return s_claim == CLAIM_EXCLUSIVE;
}

void obd_core_reserve(bool on)
{
    portENTER_CRITICAL(&s_claim_lock);
    s_reserved = on ? xTaskGetCurrentTaskHandle() : NULL;
    portEXIT_CRITICAL(&s_claim_lock);
}

bool obd_core_reserved(void)
{
    return s_reserved != NULL;
}

int obd_core_claim_state(void)
{
    return (int)s_claim;
}

esp_err_t obd_chip_claim(obd_claim_t type, TickType_t timeout)
{
    return obd_core_claim((int)type + 1 /* CLAIM_NONE offset */,
                          obd_ticks_to_ms(timeout));
}

esp_err_t obd_chip_release(void)
{
    obd_core_release();
    return ESP_OK;
}

esp_err_t obd_chip_txn_begin(TickType_t timeout)
{
    TaskHandle_t self = xTaskGetCurrentTaskHandle();
    bool already;

    portENTER_CRITICAL(&s_claim_lock);
    already = (s_txn_task == self);
    portEXIT_CRITICAL(&s_claim_lock);

    if (already)
    {
        return ESP_ERR_INVALID_STATE; /* one transaction per task */
    }

    /* take the COMMAND claim as a normal requester (no txn owner yet), then
       become the owner: nested obd_chip_request() calls skip claim/release */
    esp_err_t err = obd_core_claim(CLAIM_COMMAND,
                                   obd_ticks_to_ms(timeout));

    if (err != ESP_OK)
    {
        return err;
    }

    portENTER_CRITICAL(&s_claim_lock);
    s_txn_task = self;
    s_txn_start_us = esp_timer_get_time();
    portEXIT_CRITICAL(&s_claim_lock);
    return ESP_OK;
}

bool obd_core_txn_owned(void)
{
    bool owned;

    portENTER_CRITICAL(&s_claim_lock);
    owned = (s_txn_task != NULL && s_txn_task == xTaskGetCurrentTaskHandle());
    portEXIT_CRITICAL(&s_claim_lock);
    return owned;
}

void obd_chip_txn_end(void)
{
    portENTER_CRITICAL(&s_claim_lock);

    if (s_txn_task == xTaskGetCurrentTaskHandle())
    {
        s_txn_task = NULL;
        s_txn_restore = false;
        s_claim = CLAIM_NONE;
    }

    portEXIT_CRITICAL(&s_claim_lock);
}

esp_err_t obd_chip_claim_monitor_yielding(TickType_t timeout)
{
    return claim_wait(CLAIM_MONITOR, obd_ticks_to_ms(timeout), true);
}

bool obd_chip_command_held(void)
{
    return s_claim == CLAIM_COMMAND;
}

esp_err_t obd_chip_monitor_to_txn(void)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;
    TaskHandle_t self = xTaskGetCurrentTaskHandle();

    portENTER_CRITICAL(&s_claim_lock);

    if (s_claim == CLAIM_MONITOR && s_monitor_yields && s_txn_task == NULL)
    {
        /* one step: the park's restore is a hold of this task from the
           instant the monitor ends; its own requests nest in it, and a
           command that waits gets the chip at obd_chip_txn_end() */
        s_claim = CLAIM_COMMAND;
        s_monitor_yields = false;
        s_txn_task = self;
        s_txn_start_us = esp_timer_get_time();
        s_txn_restore = true;
        err = ESP_OK;
    }

    portEXIT_CRITICAL(&s_claim_lock);
    return err;
}

esp_err_t obd_chip_txn_to_monitor(bool yields)
{
    esp_err_t err = ESP_ERR_INVALID_STATE;

    portENTER_CRITICAL(&s_claim_lock);

    if (s_txn_task != NULL && s_txn_task == xTaskGetCurrentTaskHandle() &&
        s_claim == CLAIM_COMMAND)
    {
        /* one step: no claim can meet the chip between the two */
        s_txn_task = NULL;
        claim_take(CLAIM_MONITOR, xTaskGetCurrentTaskHandle(), yields);
        err = ESP_OK;
    }

    portEXIT_CRITICAL(&s_claim_lock);
    return err;
}
