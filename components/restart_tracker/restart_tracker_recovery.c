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
 *        brake, the stored report, the latch and the file; the
 *        acknowledgement and the latch in NVS (beside the report:
 *        RT_NVS_NAMESPACE, keys "ack" u32 and "hold" u8); the clear and the
 *        hold a user asks for.
 */
#include "restart_tracker_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "nvs.h"

#include "flash_jobs.h"

static const char *TAG = "restart_tracker";

#define RT_ACK_KEY  "ack"
#define RT_HOLD_KEY "hold"

static restart_tracker_recovery_t s_rec EXT_RAM_BSS_ATTR;
static bool s_checked;
static const char *s_file;                  /* the root's file, this start */
static restart_tracker_recovery_cb_t s_cb;

/* ---- NVS: on flash_jobs' internal stack -------------------------------------- */

typedef struct
{
    const char *key;
    bool        is_u8;
    uint32_t    value; /* in and out */
    bool        erase;
} nvs_job_t;

static esp_err_t read_job(void *arg)
{
    nvs_job_t *j = arg;
    nvs_handle_t h;

    j->value = 0;

    if (nvs_open(RT_NVS_NAMESPACE, NVS_READONLY, &h) != ESP_OK)
    {
        return ESP_ERR_NOT_FOUND;
    }

    uint8_t v8 = 0;
    esp_err_t err = j->is_u8 ? nvs_get_u8(h, j->key, &v8)
                             : nvs_get_u32(h, j->key, &j->value);

    if (j->is_u8 && err == ESP_OK)
    {
        j->value = v8;
    }

    nvs_close(h);
    return err;
}

static esp_err_t write_job(void *arg)
{
    const nvs_job_t *j = arg;
    nvs_handle_t h;
    esp_err_t err = nvs_open(RT_NVS_NAMESPACE, NVS_READWRITE, &h);

    if (err != ESP_OK)
    {
        return err;
    }

    if (j->erase)
    {
        err = nvs_erase_key(h, j->key);
        err = (err == ESP_ERR_NVS_NOT_FOUND) ? ESP_OK : err;
    }
    else
    {
        err = j->is_u8 ? nvs_set_u8(h, j->key, (uint8_t)j->value)
                       : nvs_set_u32(h, j->key, j->value);
    }

    if (err == ESP_OK)
    {
        err = nvs_commit(h);
    }

    nvs_close(h);
    return err;
}

static uint32_t nvs_read(const char *key, bool is_u8)
{
    nvs_job_t j = { .key = key, .is_u8 = is_u8 };

    return (flash_jobs_run(read_job, &j) == ESP_OK) ? j.value : 0U;
}

static esp_err_t nvs_write(const char *key, bool is_u8, uint32_t value,
                           bool erase)
{
    nvs_job_t j = { .key = key, .is_u8 = is_u8, .value = value,
                    .erase = erase };

    return flash_jobs_run(write_job, &j);
}

void rt_recovery_note_crash(void)
{
    nvs_job_t j = { .key = RT_ACK_KEY, .erase = true };
    nvs_job_t probe = { .key = RT_ACK_KEY };

    /* no ack stored: nothing written */
    if (flash_jobs_run(read_job, &probe) == ESP_OK &&
        flash_jobs_run(write_job, &j) == ESP_OK)
    {
        ESP_LOGW(TAG, "recovery: a new crash, the crash report holds again");
    }
}

/* ---- the decision of this start -------------------------------------------- */

void restart_tracker_set_recovery_hook(restart_tracker_recovery_cb_t cb)
{
    s_cb = cb;
}

void restart_tracker_recovery_force_file(const char *path)
{
    if (!s_checked && path != NULL && path[0] != '\0')
    {
        s_file = path;
    }
}

static void rules_reason(rt_rules_why_t why, uint8_t streak)
{
    switch (why)
    {
        case RT_RULES_FILE:
            snprintf(s_rec.reason, sizeof(s_rec.reason), "the file %s asks "
                     "for it", s_file);
            break;
        case RT_RULES_MANUAL:
            snprintf(s_rec.reason, sizeof(s_rec.reason), "a user asked for "
                     "it");
            break;
        case RT_RULES_STREAK:
            snprintf(s_rec.reason, sizeof(s_rec.reason), "%u runs in a row "
                     "crashed before they settled", (unsigned)streak);
            break;
        default:
            snprintf(s_rec.reason, sizeof(s_rec.reason), "runs in a row "
                     "crashed before they settled, and it was not cleared");
            break;
    }
}

static void decide(const char *task)
{
    /* PSRAM: one caller, once per start */
    static restart_tracker_report_t report EXT_RAM_BSS_ATTR;
    restart_tracker_brake_t brake;
    bool have = restart_tracker_get_report(&report) == ESP_OK;
    uint32_t ack = nvs_read(RT_ACK_KEY, false);
    uint8_t latch = (uint8_t)nvs_read(RT_HOLD_KEY, true);

    memset(&brake, 0, sizeof(brake));
    (void)restart_tracker_get_brake(&brake);
    memset(&s_rec, 0, sizeof(s_rec));
    s_rec.streak = brake.streak;

    if (have)
    {
        s_rec.report_unix = report.stored_unix;
        memcpy(s_rec.task, report.crash.task, sizeof(s_rec.task));
        s_rec.task[sizeof(s_rec.task) - 1] = '\0';
    }

    rt_rules_why_t rules = rt_recovery_rules_decide(brake.streak, latch,
                                                    s_file != NULL);

    if (rt_recovery_must_latch(brake.streak, latch))
    {
        if (nvs_write(RT_HOLD_KEY, true, RT_HOLD_AUTO, false) == ESP_OK)
        {
            latch = RT_HOLD_AUTO;
        }
        else
        {
            ESP_LOGE(TAG, "recovery: the latch was not written; the rules "
                     "are held at this start only");
        }
    }

    if (rules != RT_RULES_NONE)
    {
        s_rec.active = true;
        s_rec.level = RESTART_TRACKER_RECOVERY_RULES;
        s_rec.latched = (latch != RT_HOLD_NONE);
        s_rec.by_user = (rules == RT_RULES_MANUAL);
        s_rec.by_file = (rules == RT_RULES_FILE);
        s_rec.by_latch = (rules == RT_RULES_LATCHED);
        rules_reason(rules, brake.streak);
        return;
    }

    rt_recovery_why_t why = rt_recovery_decide(brake.streak,
                                               have ? &report : NULL, task,
                                               ack);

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

    s_rec.level = s_rec.active ? RESTART_TRACKER_RECOVERY_ADDONS : 0U;
}

const char *restart_tracker_recovery_check(const char *task)
{
    if (s_checked)
    {
        return s_rec.active ? s_rec.reason : NULL;
    }

    decide(task);
    s_checked = true;

    if (s_rec.active)
    {
        char detail[128];

        snprintf(detail, sizeof(detail), "%s held: %s",
                 (s_rec.level >= RESTART_TRACKER_RECOVERY_RULES)
                     ? "add-ons and rules" : "add-ons", s_rec.reason);
        ESP_LOGW(TAG, "recovery mode: %s; clear it with POST "
                 "/api/recovery/clear or `restart_tracker --recovery-clear`",
                 detail);

        if (s_cb != NULL)
        {
            s_cb(true, RESTART_TRACKER_SOURCE_UNKNOWN, detail);
        }
    }

    return s_rec.active ? s_rec.reason : NULL;
}

uint8_t restart_tracker_recovery_level(void)
{
    return s_checked ? s_rec.level : 0U;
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

/* ---- a user's clear and hold ---------------------------------------------- */

esp_err_t restart_tracker_recovery_clear(restart_tracker_source_t source)
{
    /* PSRAM: the HTTP worker or the console, one at a time */
    static restart_tracker_report_t report EXT_RAM_BSS_ATTR;
    esp_err_t err = ESP_OK;

    if (restart_tracker_get_report(&report) == ESP_OK)
    {
        err = nvs_write(RT_ACK_KEY, false, rt_recovery_identity(&report),
                        false);
    }

    if (err == ESP_OK)
    {
        err = nvs_write(RT_HOLD_KEY, true, 0, true);
    }

    if (err != ESP_OK)
    {
        return err;
    }

    /* the card's file: SD over its own bus, no flash cache involved */
    if (s_file != NULL && remove(s_file) != 0)
    {
        ESP_LOGW(TAG, "recovery: %s could not be removed: the next start "
                 "holds again until it is gone", s_file);
    }

    ESP_LOGW(TAG, "recovery mode cleared: the stored crash report is "
             "acknowledged (it stays readable)");

    if (s_cb != NULL)
    {
        s_cb(false, source, "cleared");
    }

    return ESP_OK;
}

esp_err_t restart_tracker_recovery_hold(restart_tracker_source_t source)
{
    esp_err_t err = nvs_write(RT_HOLD_KEY, true, RT_HOLD_MANUAL, false);

    if (err == ESP_OK)
    {
        ESP_LOGW(TAG, "recovery mode asked for: from the next start the "
                 "add-ons and the rules are held until it is cleared");

        if (s_cb != NULL)
        {
            s_cb(false, source, "asked for: add-ons and rules held from the "
                 "next start");
        }
    }

    return err;
}
