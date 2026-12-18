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
 * @file restart_tracker_recovery.c
 * @brief Recovery mode's target half: the decision of this start from the
 *        brake and the stored report, the acknowledgement in NVS (one u32
 *        beside the report: RT_NVS_NAMESPACE, key "ack"), the clear.
 */
#include "restart_tracker_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "nvs.h"

#include "flash_jobs.h"

static const char *TAG = "restart_tracker";

#define RT_ACK_KEY "ack"

static restart_tracker_recovery_t s_rec EXT_RAM_BSS_ATTR;
static bool s_checked;

static esp_err_t ack_read_job(void *arg)
{
    uint32_t *ack = arg;
    nvs_handle_t h;

    *ack = 0;

    if (nvs_open(RT_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND;
    }

    esp_err_t err = nvs_get_u32(h, RT_ACK_KEY, ack);

    nvs_close(h);
    return err;
}

static esp_err_t ack_write_job(void *arg)
{
    const uint32_t *ack = arg;
    nvs_handle_t h;
    esp_err_t err = nvs_open(RT_NVS_NAMESPACE, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_set_u32(h, RT_ACK_KEY, *ack);

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

static esp_err_t ack_erase_job(void *arg)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(RT_NVS_NAMESPACE, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    err = nvs_erase_key(h, RT_ACK_KEY);

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

void rt_recovery_note_crash(void)
{
    /* no ack stored: nothing written */
    esp_err_t err = flash_jobs_run(ack_erase_job, NULL);

    if (err == ESP_OK)
    {
        ESP_LOGW(TAG, "recovery: a new crash, the crash report holds again");
    }
}

const char *restart_tracker_recovery_check(const char *task)
{
    if (s_checked)
    {
        return s_rec.active ? s_rec.reason : NULL;
    }

    /* PSRAM: one caller, once per start */
    static restart_tracker_report_t report EXT_RAM_BSS_ATTR;
    restart_tracker_brake_t brake;
    uint32_t ack = 0;
    bool have = restart_tracker_get_report(&report) == ESP_OK;

    memset(&brake, 0, sizeof(brake));
    (void)restart_tracker_get_brake(&brake);
    (void)flash_jobs_run(ack_read_job, &ack);

    rt_recovery_why_t why = rt_recovery_decide(brake.streak,
                                               have ? &report : NULL, task,
                                               ack);

    memset(&s_rec, 0, sizeof(s_rec));
    s_rec.streak = brake.streak;

    if (have)
    {
        s_rec.report_unix = report.stored_unix;
        memcpy(s_rec.task, report.crash.task, sizeof(s_rec.task));
        s_rec.task[sizeof(s_rec.task) - 1] = '\0';
    }

    if (why == RT_RECOVERY_STREAK)
    {
        s_rec.active = true;
        snprintf(s_rec.reason, sizeof(s_rec.reason),
                 "the run before crashed before it settled (%u in a row)",
                 (unsigned)brake.streak);
    }
    else if (why == RT_RECOVERY_REPORT)
    {
        s_rec.active = true;
        s_rec.by_report = true;
        snprintf(s_rec.reason, sizeof(s_rec.reason),
                 "the stored crash report names task %s and was not "
                 "acknowledged", s_rec.task);
    }

    s_checked = true;

    if (s_rec.active)
    {
        ESP_LOGW(TAG, "recovery mode: %s; clear it with POST "
                 "/api/recovery/clear or `restart_tracker --recovery-clear`",
                 s_rec.reason);
    }

    return s_rec.active ? s_rec.reason : NULL;
}

esp_err_t restart_tracker_get_recovery(restart_tracker_recovery_t *out)
{
    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!s_checked)
    {
        return ESP_ERR_INVALID_STATE;
    }

    *out = s_rec;
    return ESP_OK;
}

esp_err_t restart_tracker_recovery_clear(void)
{
    /* PSRAM: the HTTP worker or the console, one at a time */
    static restart_tracker_report_t report EXT_RAM_BSS_ATTR;

    if (restart_tracker_get_report(&report) != ESP_OK)
    {
        return ESP_OK; /* nothing stored: a restart ends a streak alone */
    }

    uint32_t ack = rt_recovery_identity(&report);
    esp_err_t err = flash_jobs_run(ack_write_job, &ack);

    if (err == ESP_OK)
    {
        ESP_LOGW(TAG, "recovery mode cleared: the stored crash report is "
                 "acknowledged (it stays readable)");
    }

    return err;
}
