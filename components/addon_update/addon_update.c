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
 * @file addon_update.c
 * @brief The engine (2026-12-30): lifecycle, the one task (a 12 KB PSRAM
 *        stack: the TLS handshake and the list's parse run on it), the
 *        command queue, the shared state, the schedule with jitter and the
 *        sleep hold. The check runner is addon_update_check.c, the snapshot
 *        addon_update_status.c, the routes addon_update_http.c. Joins the
 *        boot through ext_manager after addon_manager.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "dev_status_manager.h"
#include "ext_manager.h"
#include "log_manager.h"
#include "sleep_manager.h"

static const char *TAG = ADU_TAG;

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;          /* internal: FreeRTOS object */
static StaticQueue_t s_cmds_buf;              /* internal: FreeRTOS object */
static uint8_t s_cmds_store[4 * sizeof(adu_cmd_t)] EXT_RAM_BSS_ATTR;
static TaskHandle_t s_task;
static StaticTask_t s_tcb;                    /* internal: FreeRTOS object */
static StackType_t s_stack[ADU_TASK_STACK] EXT_RAM_BSS_ATTR;

/* the engine's state: one PSRAM object (about 45 KB, the list most of it) */
static adu_state_t s_state EXT_RAM_BSS_ATTR;

adu_state_t *adu_state(void)
{
    return &s_state;
}

void adu_lock(void)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void adu_unlock(void)
{
    xSemaphoreGive(s_lock);
}

/* ---- providers ------------------------------------------------------------------ */

esp_err_t addon_update_set_source_provider(addon_update_source_fn fn)
{
    ADU->source = fn;
    return ESP_OK;
}

esp_err_t addon_update_set_uplink_provider(addon_update_uplink_fn fn)
{
    ADU->uplink = fn;
    return ESP_OK;
}

esp_err_t addon_update_set_busy_provider(addon_update_busy_fn fn)
{
    ADU->busy = fn;
    return ESP_OK;
}

esp_err_t addon_update_set_event_cb(addon_update_event_cb_t cb)
{
    ADU->event_cb = cb;
    return ESP_OK;
}

void adu_source_now(adu_source_t *out)
{
    const adu_config_t *cfg = adu_settings_config();
    addon_update_source_t prov;
    adu_fw_source_t fw;
    bool have_fw = false;

    if (ADU->source != NULL)
    {
        memset(&prov, 0, sizeof(prov));
        have_fw = ADU->source(&prov);
        memset(&fw, 0, sizeof(fw));
        snprintf(fw.base_url, sizeof(fw.base_url), "%s", prov.base_url);
        snprintf(fw.cert_set, sizeof(fw.cert_set), "%s", prov.cert_set);
        snprintf(fw.channel, sizeof(fw.channel), "%s", prov.channel);
    }

    adu_source_resolve(cfg->base_url, cfg->cert_set,
                       adu_settings_is_configured() ? cfg->channel : -1,
                       have_fw ? &fw : NULL, out);
}

bool adu_network_up(void)
{
    return dev_status_manager_any_set(DEV_STATUS_NETWORK_CONNECTED_MASK);
}

const char *adu_uplink(bool *is_cellular)
{
    *is_cellular = false;
    return (ADU->uplink != NULL) ? ADU->uplink(is_cellular) : "unknown";
}

bool adu_firmware_busy(void)
{
    return ADU->busy != NULL && ADU->busy();
}

void adu_notify(void)
{
    static addon_update_status_t st EXT_RAM_BSS_ATTR;
    static SemaphoreHandle_t lock;
    static StaticSemaphore_t lock_buf;

    if (ADU->event_cb == NULL)
    {
        return;
    }

    if (lock == NULL)
    {
        lock = xSemaphoreCreateMutexStatic(&lock_buf);
    }

    xSemaphoreTake(lock, portMAX_DELAY);

    if (adu_status_build(&st) == ESP_OK)
    {
        ADU->event_cb(&st);
    }

    xSemaphoreGive(lock);
}

/** The sleep hold, renewed while a job runs (nothing counts when the device
 *  was not going to sleep: the call is refused then). */
void adu_renew_hold(void)
{
    int64_t now = esp_timer_get_time();

    if (now - ADU->hold_us >= ADU_HOLD_RENEW_US)
    {
        ADU->hold_us = now;
        (void)sleep_manager_hold(ADU_HOLD_MINUTES);
    }
}

/* ---- the schedule ------------------------------------------------------------------ */

int64_t adu_jittered_interval_us(void)
{
    uint64_t base = (uint64_t)adu_settings_config()->check_interval_h * 3600ULL *
                    1000000ULL;
    int64_t jitter = (int64_t)(base / 10U);          /* +-10 % */
    int64_t r = (int64_t)(esp_random() % (uint32_t)(2 * (jitter / 1000000) + 1));

    return (int64_t)base - jitter + r * 1000000;
}

static void schedule_tick(void)
{
    const adu_config_t *cfg = adu_settings_config();
    int64_t now = esp_timer_get_time();

    if (!cfg->enabled)
    {
        ADU->next_check_us = 0;
        return;
    }

    if (!adu_network_up())
    {
        ADU->net_up_us = 0;
        return;
    }

    if (ADU->net_up_us == 0)
    {
        ADU->net_up_us = now;

        if (ADU->next_check_us == 0 || !ADU->check.checked)
        {
            ADU->next_check_us = now + (int64_t)ADU_FIRST_CHECK_S * 1000000;
        }
    }

    if (ADU->next_check_us == 0 || now < ADU->next_check_us || ADU->job.active)
    {
        return;
    }

    adu_source_t src;

    adu_source_now(&src);

    if (!src.have || src.base_is_http)
    {
        /* nobody to ask (no address yet, or a plain http one): the status
           says so; look again later, no check is made */
        ADU->next_check_us = now + (int64_t)ADU_RETRY_FAIL_S * 1000000;
        return;
    }

    if (adu_firmware_busy())
    {
        /* a firmware job or upload runs: the list can wait */
        ADU->next_check_us = now + (int64_t)ADU_RETRY_BUSY_S * 1000000;
        return;
    }

    adu_lock();

    uint32_t id = ++ADU->job_seq;

    adu_unlock();
    adu_run_check(id);
    /* adu_run_check sets the next time: the interval, or 30 minutes after a failure */
}

static void adu_task(void *arg)
{
    (void)arg;

    for (;;)
    {
        adu_cmd_t cmd;
        TickType_t wait = pdMS_TO_TICKS(ADU->job.active ? 1000 : 5000);

        if (xQueueReceive(ADU->cmds, &cmd, wait) == pdTRUE)
        {
            if (ADU->stopped)
            {
                /* 2026-12-30: an install taken while the sleep stops us ends
                   its job (`aborted`), it is not dropped with the job left
                   active for good */
                adu_drop_cmd(&cmd);
            }
            else
            {
                switch (cmd.type)
                {
                    case ADU_CMD_CHECK:
                        adu_run_check(cmd.job_id);
                        break;
                    case ADU_CMD_INSTALL:
                        adu_run_install(&cmd);
                        break;
                    default:
                        break;
                }
            }

            ESP_LOGD(TAG, "task stack headroom %u B",
                     (unsigned)uxTaskGetStackHighWaterMark(NULL));
        }

        if (ADU->stopped)
        {
            continue;
        }

        schedule_tick();

        if (ADU->job.active)
        {
            adu_renew_hold();
        }
    }
}

/* ---- the API ----------------------------------------------------------------------- */

static esp_err_t refuse(char *why, const char *code, esp_err_t err)
{
    if (why != NULL)
    {
        snprintf(why, ADDON_UPDATE_CODE_LEN, "%s", code);
    }

    return err;
}

esp_err_t addon_update_check_now(uint32_t *job_id, char *why)
{
    adu_source_t src;
    adu_cmd_t cmd = { .type = ADU_CMD_CHECK };

    if (why != NULL)
    {
        why[0] = '\0';
    }

    if (!ADU->started || ADU->stopped)
    {
        return refuse(why, "busy", ESP_ERR_INVALID_STATE);
    }

    adu_lock();

    /* 2026-12-30: only a running CHECK is joined; an install job (even in its
       own `checking` step) is busy, and its id is not handed out. A check that
       waits in the queue is joined too (no second queue entry): quick requests
       cannot fill the queue an install needs */
    adu_check_request_t what = adu_check_request(ADU->job.active, ADU->job.install,
                                                 ADU->job.state ==
                                                 ADDON_UPDATE_JOB_CHECKING,
                                                 ADU->check_queued != 0U);

    if (what == ADU_CHECK_JOIN || what == ADU_CHECK_JOIN_QUEUED || what == ADU_CHECK_BUSY)
    {
        if (what != ADU_CHECK_BUSY && job_id != NULL)
        {
            *job_id = (what == ADU_CHECK_JOIN) ? ADU->job.id : ADU->check_queued;
        }

        adu_unlock();
        return (what != ADU_CHECK_BUSY) ? ESP_OK
                                        : refuse(why, "busy", ESP_ERR_INVALID_STATE);
    }

    adu_unlock();
    adu_source_now(&src);

    if (!src.have)
    {
        return refuse(why, "no_source", ESP_ERR_NOT_ALLOWED);
    }

    if (src.base_is_http)
    {
        return refuse(why, "not_https", ESP_ERR_NOT_ALLOWED);
    }

    if (adu_firmware_busy())
    {
        return refuse(why, "busy_firmware", ESP_ERR_NOT_ALLOWED);
    }

    if (!adu_network_up())
    {
        return refuse(why, "no_network", ESP_ERR_NOT_ALLOWED);
    }

    adu_lock();

    /* 2026-12-30: another request queued one while the checks above ran */
    if (ADU->check_queued != 0U)
    {
        if (job_id != NULL)
        {
            *job_id = ADU->check_queued;
        }

        adu_unlock();
        return ESP_OK;
    }

    cmd.job_id = ++ADU->job_seq;

    if (xQueueSend(ADU->cmds, &cmd, 0) != pdTRUE)
    {
        /* a full queue is busy (409), not an error of ours (2026-12-30) */
        adu_unlock();
        return refuse(why, "busy", ESP_ERR_INVALID_STATE);
    }

    ADU->check_queued = cmd.job_id;

    if (job_id != NULL)
    {
        *job_id = cmd.job_id;
    }

    adu_unlock();
    return ESP_OK;
}

esp_err_t addon_update_status(addon_update_status_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!ADU->inited)
    {
        return ESP_ERR_INVALID_STATE;
    }

    return adu_status_build(out);
}

/* ---- lifecycle ---------------------------------------------------------------------- */

esp_err_t addon_update_init(void)
{
    static const log_descriptor_t LOG_DESC = { ADU_TAG, ESP_LOG_INFO };
    esp_err_t err;

    if (ADU->inited)
    {
        return ESP_OK;
    }

    (void)log_manager_register(&LOG_DESC);
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    ADU->cmds = xQueueCreateStatic(4, sizeof(adu_cmd_t), s_cmds_store, &s_cmds_buf);
    ADU->inited = true;
    err = adu_settings_register();

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "the `addons_update` settings were not registered: %s",
                 esp_err_to_name(err));
        return err;
    }

    return adu_register_http();
}

esp_err_t addon_update_start(void)
{
    if (!ADU->inited || !adu_settings_is_configured())
    {
        return ESP_ERR_INVALID_STATE;
    }

    if (ADU->started)
    {
        ADU->stopped = false;
        return ESP_OK;
    }

    s_task = xTaskCreateStatic(adu_task, ADU_TAG, ADU_TASK_STACK, NULL,
                               ADU_TASK_PRIO, s_stack, &s_tcb);

    if (s_task == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    ADU->started = true;

    adu_source_t src;

    adu_source_now(&src);
    ESP_LOGI(TAG, "add-on updates: channel %s, every %lu h%s, %s",
             adu_channel_str(src.channel),
             (unsigned long)adu_settings_config()->check_interval_h,
             adu_settings_config()->enabled ? "" : " (scheduled check off)",
             src.have ? "list address known" : "no list address yet");
    return ESP_OK;
}

bool addon_update_installing(void)
{
    bool writing;

    if (!ADU->inited)
    {
        return false;
    }

    adu_lock();
    writing = ADU->job.active && ADU->job.state == ADDON_UPDATE_JOB_INSTALLING;
    adu_unlock();
    return writing;
}

esp_err_t addon_update_stop(void)
{
    /* 2026-12-30: the flags under the lock, so the job's look before
       `installing` (also under it) sees them or has already gone on */
    adu_lock();
    ADU->stopped = true;
    ADU->abort = true;
    adu_unlock();

    /* a job that is already writing the package is finished, never cut off
       (2026-12-30): before `installing` it ends `aborted` by itself; once
       installing the sleep waits for the writes (a package is a few hundred
       ms of flash work), 20 s at the most */
    for (int i = 0; i < ADU_STOP_WAIT_MS / 100; i++)
    {
        if (!addon_update_installing())
        {
            break;
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }

    return ESP_OK;
}

/* a pack of the base build, after addon_manager (1000): main calls nothing of it */
WICAN_EXTENSION(addon_update, 1010,
                .init_late = addon_update_init,
                .start_late = addon_update_start,
                .stop = addon_update_stop);
