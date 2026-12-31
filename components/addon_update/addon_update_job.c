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
 * @file addon_update_job.c
 * @brief The install job on the component's task (2026-12-30, phase 3):
 *        checking (the list read again, the release resolved again: a yank,
 *        a firmware too old and the permission confirm are judged on what
 *        the list says NOW) -> downloading (a PSRAM buffer of exactly the
 *        listed size) -> verifying (size, sha256) -> installing
 *        (addon_manager_install_buffer, which holds the package to the
 *        release the list describes) -> installed / failed / aborted. The
 *        buffer is freed on every path. An abort or the sleep stop ends the
 *        job before `installing`, never after: once the package is being
 *        written it is finished (the stop waits for it).
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "dev_status_manager.h"
#include "restart_tracker.h"

static const char *TAG = ADU_TAG;

/* what the job works on, copied out of the state under the lock */
typedef struct
{
    uint32_t job_id;
    char     id[ADDON_ID_LEN];
    char     version[ADDON_VERSION_LEN];   /**< as asked, "" = the offered one   */
    char     from[ADDON_VERSION_LEN];      /**< the installed version the request saw */
    char     confirm[ADU_CONFIRM_LEN];
    uint32_t flags;
    adu_release_t rel;                     /**< the release to install            */
    adu_source_t  src;
} job_ctx_t;

/* ---- last results ------------------------------------------------------------- */

void adu_result_put(const char *id, const char *from, const char *to,
                    addon_update_job_state_t state, const char *error,
                    const char *detail)
{
    addon_update_result_t *slot = NULL;

    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        if (ADU->results[i].valid && strcmp(ADU->results[i].id, id) == 0)
        {
            slot = &ADU->results[i];
            break;
        }

        if (slot == NULL && !ADU->results[i].valid)
        {
            slot = &ADU->results[i];
        }
    }

    if (slot == NULL)
    {
        slot = &ADU->results[0];        /* every slot is another add-on's: the oldest goes */

        for (size_t i = 1; i < ADDON_MAX; i++)
        {
            if (ADU->results[i].time < slot->time)
            {
                slot = &ADU->results[i];
            }
        }
    }

    memset(slot, 0, sizeof(*slot));
    slot->valid = true;
    snprintf(slot->id, sizeof(slot->id), "%s", id);
    snprintf(slot->from, sizeof(slot->from), "%s", from);
    snprintf(slot->to, sizeof(slot->to), "%s", to);
    slot->state = state;
    snprintf(slot->error, sizeof(slot->error), "%s", error);
    snprintf(slot->detail, sizeof(slot->detail), "%s", detail);
    slot->time = (int64_t)time(NULL);

    if (slot->time < 1600000000LL)
    {
        slot->time = 0;
    }
}

const addon_update_result_t *adu_result_get(const char *id)
{
    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        if (ADU->results[i].valid && strcmp(ADU->results[i].id, id) == 0)
        {
            return &ADU->results[i];
        }
    }

    return NULL;
}

/* ---- the job's steps ------------------------------------------------------------- */

static bool stop_wanted(void)
{
    return ADU->abort || ADU->stopped;
}

static void set_state(addon_update_job_state_t st)
{
    adu_lock();
    ADU->job.state = st;
    adu_unlock();
    adu_notify();
}

/** The job's end: the state, the code, the last result. Not under the lock. */
static void end_job(addon_update_job_state_t st, const char *code, const char *detail)
{
    char addon[ADDON_ID_LEN];
    char version[ADDON_VERSION_LEN];

    adu_lock();
    ADU->job.state = st;
    ADU->job.active = false;
    snprintf(ADU->job.error, sizeof(ADU->job.error), "%s", code);
    snprintf(ADU->job.detail, sizeof(ADU->job.detail), "%s", detail);
    ADU->job.restart_needed = st == ADDON_UPDATE_JOB_INSTALLED;
    adu_result_put(ADU->job.addon, ADU->job.from, ADU->job.version, st, code, detail);
    snprintf(addon, sizeof(addon), "%s", ADU->job.addon);
    snprintf(version, sizeof(version), "%s", ADU->job.version);
    adu_unlock();

    if (st == ADDON_UPDATE_JOB_INSTALLED)
    {
        ESP_LOGI(TAG, "%s %s installed: it starts after a restart", addon, version);
    }
    else
    {
        ESP_LOGW(TAG, "%s %s: %s%s%s", addon, version, code, detail[0] ? ": " : "",
                 detail);
    }

    adu_notify();
}

static void fail(const char *code, const char *detail)
{
    end_job(ADDON_UPDATE_JOB_FAILED, code, detail);
}

static void aborted(void)
{
    end_job(ADDON_UPDATE_JOB_ABORTED, "aborted", "");
}

/** The network and the policy: WiFi only, no firmware job, a list address. */
static bool check_path(job_ctx_t *c)
{
    bool cell = false;

    adu_source_now(&c->src);

    if (!c->src.have || c->src.base_is_http)
    {
        fail(c->src.have ? "not_https" : "no_source", "");
        return false;
    }

    if (!adu_network_up())
    {
        fail("no_network", "");
        return false;
    }

    (void)adu_uplink(&cell);

    if (cell)
    {
        fail("cellular_blocked", "");
        return false;
    }

    if (adu_firmware_busy())
    {
        fail("busy_firmware", "");
        return false;
    }

    return true;
}

/** The list again, the release resolved again. On success @p c->rel is the
 *  release to install. */
static bool resolve_again(job_ctx_t *c)
{
    static addon_info_t infos[ADDON_MAX] EXT_RAM_BSS_ATTR;  /* the task's alone */
    const char *running = dev_status_manager_app_version();
    adu_outcome_t o;
    adu_plan_t plan;
    char added[ADU_ADDED_LEN];
    const addon_info_t *inst = NULL;
    size_t n;

    adu_refresh_list(&o);

    adu_lock();

    /* a read that failed is not a read: a yank must beat the list held from
       before (2026-12-30), so the install needs this read to succeed (an
       unchanged list, the ETag answer, counts as read) */
    if (!o.ok || !ADU->list_valid)
    {
        const char *code = !o.ok ? o.error
                                 : (ADU->list_state == ADU_LIST_NO_LIST) ? "no_list"
                                                                         : "no_manifest";

        adu_unlock();
        fail(code, "the release list could not be read again before installing");
        return false;
    }

    n = addon_manager_list(infos, ADDON_MAX);

    for (size_t i = 0; i < n; i++)
    {
        if (infos[i].state != ADDON_STATE_REMOVED && strcmp(infos[i].id, c->id) == 0)
        {
            inst = &infos[i];
        }
    }

    adu_install_resolve(&ADU->list, c->id, c->version,
                        (inst == NULL) ? NULL
                        : (inst->installed_version_pending[0] != '\0')
                              ? inst->installed_version_pending
                              : inst->version,
                        c->src.channel, running, addon_manager_firmware_ok,
                        (c->flags & ADDON_UPDATE_FLAG_DOWNGRADE) != 0U, &plan);

    if (!plan.ok || plan.already || inst == NULL)
    {
        char detail[ADDON_UPDATE_DETAIL_LEN] = "";

        adu_unlock();

        if (plan.needs_fw[0] != '\0')
        {
            snprintf(detail, sizeof(detail), "needs firmware %s", plan.needs_fw);
        }

        fail(adu_resolve_failure_code(inst != NULL, plan.ok, plan.code), detail);
        return false;
    }

    c->rel = *plan.rel;

    /* the permissions the release asks for NOW must be the ones confirmed */
    if (!adu_confirm_check(&inst->perms, &c->rel.perms, c->confirm, added,
                           sizeof(added)))
    {
        adu_unlock();
        fail("needs_confirm_permissions", added);
        return false;
    }

    adu_unlock();
    return true;
}

/** Memory before the buffer is taken: false = failed (the job ended). */
static bool memory_ok(uint32_t size)
{
    size_t largest = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (!adu_psram_ok(largest, size))
    {
        fail("no_memory", "");
        return false;
    }

    if (!adu_tls_ram_ok(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                        heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                         MALLOC_CAP_8BIT)))
    {
        fail("insufficient_ram", "");
        return false;
    }

    return true;
}

/** Download, verify and install @p buf. Ends the job on every path. */
static bool stage_and_install(const job_ctx_t *c, uint8_t *buf)
{
    static adu_dl_result_t dl EXT_RAM_BSS_ATTR;     /* the task's alone */
    addon_install_opts_t opts =
    {
        .want_id = c->id,
        .want_version = c->rel.version,
        .want_perms = &c->rel.perms,
        .who = "addon_update",
        .by_device = true,              /* the job's own record, not a request's */
        .want_from = c->from,           /* 2026-12-30: not over another version  */
    };
    addon_install_result_t ir;
    const char *bad;

    adu_lock();
    ADU->job.state = ADDON_UPDATE_JOB_DOWNLOADING;
    ADU->job.total = c->rel.size;
    ADU->job.received = 0;
    ADU->job.attempt = 1;
    adu_unlock();
    adu_notify();

    if (adu_download(c->rel.url, c->src.cert_set, buf, c->rel.size, &dl) != ESP_OK)
    {
        if (strcmp(dl.code, "aborted") == 0)
        {
            aborted();
        }
        else
        {
            fail(dl.code, dl.detail);
        }

        return false;
    }

    set_state(ADDON_UPDATE_JOB_VERIFYING);
    bad = adu_verify(dl.received, c->rel.size, dl.digest, c->rel.sha256);

    if (bad[0] != '\0')
    {
        fail(bad, (strcmp(bad, "size_mismatch") == 0)
                      ? "the package is not the size the release list says"
                      : "the package is not the one the release list describes");
        return false;
    }

    /* the last place to stop: after this the package is written. Under the
       lock, so the sleep stop (which sets its flags under it) and a firmware
       job that began since the first look cannot slip past (2026-12-30) */
    adu_lock();

    /* 2026-12-30: a restart that was decided (restart_tracker_restart() sets it
       before its hold and hooks) stops the job here; one that comes after the
       state below is waited for by the restart hold (addon_update_installing(),
       which takes this lock) */
    adu_start_t go = adu_install_start_decision(stop_wanted(), restart_tracker_restarting(),
                                                adu_firmware_busy());

    if (go == ADU_START_GO)
    {
        ADU->job.state = ADDON_UPDATE_JOB_INSTALLING;
    }

    adu_unlock();

    if (go != ADU_START_GO)
    {
        if (go == ADU_START_STOP)
        {
            aborted();
        }
        else if (go == ADU_START_RESTARTING)
        {
            end_job(ADDON_UPDATE_JOB_ABORTED, "aborted", ADU_RESTARTING_DETAIL);
        }
        else
        {
            fail("busy_firmware", "a firmware job began while the package was fetched");
        }

        return false;
    }

    adu_notify();

    if (addon_manager_install_buffer(buf, c->rel.size, &opts, &ir) != ESP_OK)
    {
        char detail[ADDON_UPDATE_DETAIL_LEN];

        snprintf(detail, sizeof(detail), "%s", ir.error);
        fail(adu_install_refusal_code(ir.error), detail);
        return false;
    }

    end_job(ADDON_UPDATE_JOB_INSTALLED, "", "");
    return true;
}

/** The restart, on a task of its own with an internal stack (2026-12-30). */
static void restart_task(void *arg)
{
    vTaskDelay(pdMS_TO_TICKS(ADU_RESTART_DELAY_MS));
    restart_tracker_restart(RESTART_TRACKER_PLANNED_REASON_ADDON_UPDATE,
                            RESTART_TRACKER_SOURCE_UNKNOWN, (uint32_t)(uintptr_t)arg);
}

void adu_run_install(const adu_cmd_t *cmd)
{
    static job_ctx_t c EXT_RAM_BSS_ATTR;            /* the task's alone */
    uint8_t *buf;

    adu_lock();

    if (!ADU->job.active || !ADU->job.install || ADU->job.id != cmd->job_id)
    {
        adu_unlock();
        return;                 /* a command for a job that is gone */
    }

    memset(&c, 0, sizeof(c));
    c.job_id = cmd->job_id;
    c.flags = ADU->job.flags;
    snprintf(c.id, sizeof(c.id), "%s", ADU->job.addon);
    snprintf(c.confirm, sizeof(c.confirm), "%s", ADU->job.confirm);
    snprintf(c.from, sizeof(c.from), "%s", ADU->job.from);
    /* pinned to the release the request resolved to: the list is judged again
       for THAT version (withdrawn? firmware? channel?), a newer one that
       appeared meanwhile is not installed unconfirmed */
    snprintf(c.version, sizeof(c.version), "%s", ADU->job.version);
    adu_unlock();

    ADU->hold_us = 0;
    adu_renew_hold();
    adu_notify();

    if (!check_path(&c))
    {
        return;
    }

    if (stop_wanted())
    {
        aborted();
        return;
    }

    if (!resolve_again(&c))
    {
        return;
    }

    if (stop_wanted())
    {
        aborted();
        return;
    }

    if (!memory_ok(c.rel.size))
    {
        return;
    }

    buf = heap_caps_malloc(c.rel.size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);

    if (buf == NULL)
    {
        fail("no_memory", "");
        return;
    }

    bool installed = stage_and_install(&c, buf);

    heap_caps_free(buf);

    if (installed && (c.flags & ADDON_UPDATE_FLAG_RESTART) != 0U)
    {
        ESP_LOGI(TAG, "restarting in %d ms to start %s", ADU_RESTART_DELAY_MS, c.id);

        /* internal: the restart runs the shutdown handlers (as fw_update does);
           this task's stack is PSRAM (2026-12-30) */
        if (xTaskCreate(restart_task, "adu_restart", 3072,
                        (void *)(uintptr_t)c.job_id, 5, NULL) != pdPASS)
        {
            /* 2026-12-30: never on this task (PSRAM stack). The job is already
               `installed` with restart_needed set: the UI says "restart the
               WiCAN to finish", which is what is left to do */
            ESP_LOGW(TAG, "%s installed, but the restart task did not start: "
                     "restart the WiCAN to finish", c.id);
        }
    }
}

void adu_drop_cmd(const adu_cmd_t *cmd)
{
    adu_lock();

    if (cmd->type == ADU_CMD_CHECK && ADU->check_queued == cmd->job_id)
    {
        ADU->check_queued = 0U;   /* 2026-12-30: a dropped check is not waiting */
    }

    bool ends = adu_stopped_cmd_ends_job(cmd->type == ADU_CMD_INSTALL, cmd->job_id,
                                         ADU->job.active, ADU->job.install, ADU->job.id);

    adu_unlock();

    if (ends)
    {
        aborted();
    }
}
