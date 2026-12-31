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
 * @file addon_update_api.c
 * @brief The install and abort requests (2026-12-30, phase 3): every
 *        synchronous refusal of the install, judged on the list the device
 *        holds, in a fixed order, then the job is created and queued for the
 *        task (addon_update_job.c). The decisions themselves are pure
 *        (addon_update_install_core.c); this file gathers what they need.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"

#include "dev_status_manager.h"

static esp_err_t refuse(char *why, const char *code)
{
    if (why != NULL)
    {
        snprintf(why, ADDON_UPDATE_CODE_LEN, "%s", code);
    }

    return ESP_ERR_NOT_ALLOWED;
}

/** The job as a request answers it (under the lock). */
static void answer_from_job(addon_update_install_t *out, bool same_job)
{
    out->job_id = ADU->job.id;
    out->same_job = same_job;
    out->state = ADU->job.state;
    snprintf(out->addon, sizeof(out->addon), "%s", ADU->job.addon);
    snprintf(out->version, sizeof(out->version), "%s", ADU->job.version);
    snprintf(out->from, sizeof(out->from), "%s", ADU->job.from);
}

/** The refusals that come from the network and the policy, not the list. */
static const char *path_refusal(void)
{
    adu_source_t src;
    bool cell = false;

    if (adu_firmware_busy())
    {
        return "busy_firmware";
    }

    if (!adu_network_up())
    {
        return "no_network";
    }

    (void)adu_uplink(&cell);

    if (cell)
    {
        return "cellular_blocked";
    }

    adu_source_now(&src);

    if (!src.have)
    {
        return "no_source";
    }

    return src.base_is_http ? "not_https" : NULL;
}

/** The memory the job needs, before it is queued (the job asks again). */
static const char *memory_refusal(uint32_t size)
{
    if (!adu_psram_ok(heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM |
                                                       MALLOC_CAP_8BIT), size))
    {
        return "no_memory";
    }

    return adu_tls_ram_ok(heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                          heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL |
                                                           MALLOC_CAP_8BIT))
               ? NULL : "insufficient_ram";
}

/** The installed add-on @p id in @p infos, NULL when there is none. */
static const addon_info_t *find_installed(const addon_info_t *infos, size_t n,
                                          const char *id)
{
    for (size_t i = 0; i < n; i++)
    {
        if (infos[i].state != ADDON_STATE_REMOVED && strcmp(infos[i].id, id) == 0)
        {
            return &infos[i];
        }
    }

    return NULL;
}

/** Create the job (under the lock) and queue it. */
static esp_err_t start_job(const char *id, const char *from, const adu_release_t *rel,
                           const char *confirm, uint32_t flags,
                           addon_update_install_t *out, char *why)
{
    adu_cmd_t cmd = { .type = ADU_CMD_INSTALL };

    memset(&ADU->job, 0, sizeof(ADU->job));
    ADU->job.active = true;
    ADU->job.install = true;
    ADU->job.id = ++ADU->job_seq;
    ADU->job.state = ADDON_UPDATE_JOB_CHECKING;
    ADU->job.total = rel->size;
    ADU->job.flags = flags;
    snprintf(ADU->job.addon, sizeof(ADU->job.addon), "%s", id);
    snprintf(ADU->job.version, sizeof(ADU->job.version), "%s", rel->version);
    snprintf(ADU->job.from, sizeof(ADU->job.from), "%s", from);
    snprintf(ADU->job.confirm, sizeof(ADU->job.confirm), "%s", (confirm != NULL) ? confirm : "");
    ADU->abort = false;
    cmd.job_id = ADU->job.id;
    answer_from_job(out, false);

    if (xQueueSend(ADU->cmds, &cmd, 0) != pdTRUE)
    {
        /* 2026-12-30: a full queue is the busy answer (409), not a 500 */
        memset(&ADU->job, 0, sizeof(ADU->job));
        return refuse(why, "busy");
    }

    return ESP_OK;
}

/** The request, under the lock; @p infos is addon_manager's list. */
static esp_err_t decide(const char *id, const char *version, const char *confirm,
                        uint32_t flags, const addon_info_t *infos, size_t n,
                        addon_update_install_t *out, char *why)
{
    const addon_info_t *inst = find_installed(infos, n, id);
    bool named = version != NULL && version[0] != '\0';
    const char *effective;
    const char *code;
    adu_source_t src;
    adu_plan_t plan;

    if (inst == NULL)
    {
        return refuse(why, "unknown_addon");
    }

    effective = (inst->installed_version_pending[0] != '\0')
                    ? inst->installed_version_pending
                    : inst->version;

    if (named && strcmp(version, effective) == 0)
    {
        out->already = true;
        snprintf(out->addon, sizeof(out->addon), "%s", id);
        snprintf(out->version, sizeof(out->version), "%s", effective);
        snprintf(out->from, sizeof(out->from), "%s", effective);
        return ESP_OK;
    }

    code = path_refusal();

    if (code != NULL)
    {
        return refuse(why, code);
    }

    if (!ADU->list_valid)
    {
        return refuse(why, (ADU->list_state == ADU_LIST_NO_LIST) ? "no_list"
                                                                 : "no_manifest");
    }

    adu_source_now(&src);
    adu_install_resolve(&ADU->list, id, version, effective, src.channel,
                        dev_status_manager_app_version(), addon_manager_firmware_ok,
                        (flags & ADDON_UPDATE_FLAG_DOWNGRADE) != 0U, &plan);

    if (!plan.ok)
    {
        snprintf(out->needs_fw, sizeof(out->needs_fw), "%s", plan.needs_fw);
        return refuse(why, plan.code);
    }

    if (!adu_confirm_check(&inst->perms, &plan.rel->perms, confirm, out->added,
                           sizeof(out->added)))
    {
        return refuse(why, "needs_confirm_permissions");
    }

    code = memory_refusal(plan.rel->size);

    if (code != NULL)
    {
        return refuse(why, code);
    }

    return start_job(id, effective, plan.rel, confirm, flags, out, why);
}

esp_err_t addon_update_install(const char *id, const char *version,
                               const char *confirm_csv, uint32_t flags,
                               addon_update_install_t *out, char *why)
{
    /* addon_manager's copy of the installed add-ons: PSRAM, under the lock */
    static addon_info_t s_infos[ADDON_MAX] EXT_RAM_BSS_ATTR;
    esp_err_t err;

    if (why != NULL)
    {
        why[0] = '\0';
    }

    if (out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));

    if (id == NULL || !adu_id_valid(id))
    {
        return refuse(why, "unknown_addon");
    }

    if (!ADU->started || ADU->stopped)
    {
        return refuse(why, "busy");
    }

    adu_lock();

    if (ADU->job.active)
    {
        bool same = ADU->job.install && strcmp(ADU->job.addon, id) == 0 &&
                    (version == NULL || version[0] == '\0' ||
                     strcmp(ADU->job.version, version) == 0);

        if (same)
        {
            answer_from_job(out, true);
        }

        adu_unlock();
        return same ? ESP_OK : refuse(why, "busy");
    }

    err = decide(id, version, confirm_csv, flags, s_infos,
                 addon_manager_list(s_infos, ADDON_MAX), out, why);
    adu_unlock();
    return err;
}

esp_err_t addon_update_abort(uint32_t *job_id, char *why)
{
    esp_err_t err = ESP_OK;
    const char *code = "";

    adu_lock();

    if (job_id != NULL)
    {
        *job_id = ADU->job.id;
    }

    if (!ADU->job.active || !ADU->job.install)
    {
        err = ESP_ERR_NOT_FOUND;
        code = "no_job";
    }
    else if (ADU->job.state == ADDON_UPDATE_JOB_INSTALLING)
    {
        err = ESP_ERR_INVALID_STATE;
        code = "too_late";
    }
    else
    {
        ADU->abort = true;
    }

    adu_unlock();

    if (why != NULL)
    {
        snprintf(why, ADDON_UPDATE_CODE_LEN, "%s", code);
    }

    return err;
}
