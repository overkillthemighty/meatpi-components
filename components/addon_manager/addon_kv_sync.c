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
 * @file addon_kv_sync.c
 * @brief The stores before a planned restart (2026-12-31): kv.json is
 *        written at most once a minute, so a restart would lose the last
 *        minute of store.set(). A pre-restart hook asks addon_run to write
 *        every changed store now and waits for it, a second at most.
 */
#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"
#include "esp_log.h"

#include "restart_tracker.h"

#include "addon_kv_sync.h"
#include "addon_manager_private.h"

#define SYNC_WAIT_MS 1000

static const char *TAG = "addon_manager";

static volatile bool s_want;
static StaticSemaphore_t s_done_obj;    /* internal: FreeRTOS */
static SemaphoreHandle_t s_done;
static TaskHandle_t s_run_task;
static const volatile bool *s_halted;  /* addon_run writes it */

bool addon_kv_sync_wanted(void)
{
    return s_want;
}

void addon_kv_sync_done(bool wanted)
{
    /* only a pass that saw the flag at its start wrote every store: a flag
       raised in the middle waits for the next pass (2026-12-31) */
    if (wanted && s_want)
    {
        s_want = false;
        (void)xSemaphoreGive(s_done);
    }
}

static void on_pre_restart(restart_tracker_planned_reason_t reason,
                           restart_tracker_source_t source, uint32_t flags)
{
    (void)reason;
    (void)source;
    (void)flags;

    /* addon_run cannot wait for itself (no restart is asked from it
       today); halted: stopped for sleep, the stores were written then */
    if (s_done == NULL || xTaskGetCurrentTaskHandle() == s_run_task ||
        (s_halted != NULL && *s_halted))
    {
        return;
    }

    (void)xSemaphoreTake(s_done, 0);
    s_want = true;
    addon_wake();

    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(SYNC_WAIT_MS)) != pdTRUE)
    {
        ESP_LOGW(TAG, "stores not confirmed written before the restart");
    }

    s_want = false;
}

void addon_kv_sync_start(TaskHandle_t run_task, const volatile bool *halted)
{
    s_run_task = run_task;
    s_halted = halted;

    if (s_done == NULL)
    {
        s_done = xSemaphoreCreateBinaryStatic(&s_done_obj);
    }

    if (restart_tracker_add_pre_restart_hook(on_pre_restart) != ESP_OK)
    {
        ESP_LOGW(TAG, "no restart hook: a restart may lose the last minute of "
                 "store changes");
    }
}
