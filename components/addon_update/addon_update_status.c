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
 * @file addon_update_status.c
 * @brief The snapshot GET /api/addon_update, the console and (later) the HA
 *        push read (2026-12-30): the settings as applied, the uplink, the
 *        last check, every installed add-on against the list, the job. RAM
 *        only: it reads addon_manager's list (a copy under its own lock) and
 *        this component's state, never the flash or the network.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_timer.h"

#include "dev_status_manager.h"

const char *adu_job_state_str(addon_update_job_state_t s)
{
    switch (s)
    {
        case ADDON_UPDATE_JOB_CHECKING:    return "checking";
        case ADDON_UPDATE_JOB_DOWNLOADING: return "downloading";
        case ADDON_UPDATE_JOB_VERIFYING:   return "verifying";
        case ADDON_UPDATE_JOB_INSTALLING:  return "installing";
        case ADDON_UPDATE_JOB_INSTALLED:   return "installed";
        case ADDON_UPDATE_JOB_FAILED:      return "failed";
        case ADDON_UPDATE_JOB_ABORTED:     return "aborted";
        default:                           return "idle";
    }
}

static const char *state_word(addon_state_t st)
{
    static const char *const NAMES[] =
    {
        [ADDON_STATE_INVALID]  = "invalid",
        [ADDON_STATE_LOADED]   = "loaded",
        [ADDON_STATE_RUNNING]  = "running",
        [ADDON_STATE_STOPPED]  = "stopped",
        [ADDON_STATE_CRASHED]  = "crashed",
        [ADDON_STATE_DISABLED] = "disabled",
        [ADDON_STATE_SKIPPED]  = "skipped",
        [ADDON_STATE_REMOVED]  = "removed",
        [ADDON_STATE_ENABLED]  = "enabled",
    };

    return ((size_t)st < sizeof(NAMES) / sizeof(NAMES[0])) ? NAMES[st] : "?";
}

/** The reason a row carries when there is no list to read. */
static const char *no_list_reason(adu_list_state_t st, const adu_source_t *src)
{
    if (src->have && src->base_is_http)
    {
        return "not_https";
    }

    return (st == ADU_LIST_NO_LIST) ? "no_list" : "no_manifest";
}

/** The release shown as "latest" (the offer, or the one the firmware is too
 *  old for) with the permissions it would add to @p old. */
static void fill_latest(addon_update_item_t *it, const adu_release_t *r,
                        const addon_perms_t *old, const char *base)
{
    addon_perms_t none;

    memset(&none, 0, sizeof(none));
    it->have_latest = true;
    snprintf(it->latest_version, sizeof(it->latest_version), "%s", r->version);
    snprintf(it->latest_date, sizeof(it->latest_date), "%s", r->date);
    snprintf(it->latest_summary, sizeof(it->latest_summary), "%s", r->summary);
    it->latest_size = r->size;
    adu_notes_url(base, r->notes, it->latest_notes_url, sizeof(it->latest_notes_url));
    snprintf(it->latest_min_fw, sizeof(it->latest_min_fw), "%s", r->min_fw);
    (void)addon_manager_perms_added(&none, &r->perms, it->latest_permissions,
                                    sizeof(it->latest_permissions));
    it->latest_psram_kb = r->psram_kb;
    it->latest_sd_kb = r->sd_kb;
    snprintf(it->latest_cpu, sizeof(it->latest_cpu), "%s", r->cpu);
    it->added_count = (uint8_t)addon_manager_perms_added(
        old, &r->perms, it->added_permissions, sizeof(it->added_permissions));
}

/** One installed add-on against the list (under the lock). */
static void fill_item(addon_update_item_t *it, const addon_info_t *info,
                      const adu_source_t *src, const char *running)
{
    adu_selection_t sel;
    const adu_addon_t *a = adu_list_find(&ADU->list, info->id);
    /* a package installed this boot that waits for its restart is what is on
       the flash: it is the version to compare, or the same update would be
       offered again */
    const char *effective = (info->installed_version_pending[0] != '\0')
                                ? info->installed_version_pending
                                : info->version;

    memset(it, 0, sizeof(*it));
    snprintf(it->id, sizeof(it->id), "%s", info->id);
    snprintf(it->name, sizeof(it->name), "%s", (a != NULL) ? a->name
             : (info->name[0] != '\0') ? info->name : info->id);
    snprintf(it->state, sizeof(it->state), "%s", state_word(info->state));
    snprintf(it->installed, sizeof(it->installed), "%s", info->version);
    snprintf(it->pending, sizeof(it->pending), "%s", info->installed_version_pending);

    const addon_update_result_t *res = adu_result_get(info->id);

    if (res != NULL)
    {
        it->last_result = *res;
    }

    if (!ADU->list_valid)
    {
        snprintf(it->reason, sizeof(it->reason), "%s",
                 no_list_reason(ADU->list_state, src));
        return;
    }

    adu_select(&ADU->list, info->id, effective, src->channel, running,
               addon_manager_firmware_ok, &sel);
    it->known = sel.known;
    it->installed_yanked = sel.installed_yanked;
    snprintf(it->yank_reason, sizeof(it->yank_reason), "%s", sel.yank_reason);
    it->available = sel.available;
    it->installable = sel.available && sel.offer != NULL;
    snprintf(it->reason, sizeof(it->reason), "%s", sel.reason);
    snprintf(it->needs_fw, sizeof(it->needs_fw), "%s", sel.needs_fw);

    const adu_release_t *shown = (sel.offer != NULL) ? sel.offer : sel.blocked;

    if (shown != NULL)
    {
        fill_latest(it, shown, &info->perms, ADU->list_base);
    }
}

/** The job and the last check (under the lock). */
static void fill_engine(addon_update_status_t *o)
{
    const adu_check_t *c = &ADU->check;
    const adu_job_t *j = &ADU->job;

    o->checked = c->checked;
    o->check_time = c->time;
    o->check_ok = c->ok;
    snprintf(o->check_error, sizeof(o->check_error), "%s", c->error);
    o->etag_hit = c->etag_hit;
    o->checks = c->count;
    o->check_age_s = c->checked ? (uint32_t)((esp_timer_get_time() - c->mono_us) / 1000000)
                                : 0;
    o->next_in_s = -1;

    if (ADU->next_check_us != 0 && adu_settings_config()->enabled)
    {
        int64_t d = ADU->next_check_us - esp_timer_get_time();

        o->next_in_s = (d > 0) ? (int32_t)(d / 1000000) : 0;
    }

    o->job_active = j->active;
    o->job_id = j->id;
    o->job_state = j->state;
    snprintf(o->job_addon, sizeof(o->job_addon), "%s", j->addon);
    snprintf(o->job_version, sizeof(o->job_version), "%s", j->version);
    snprintf(o->job_from, sizeof(o->job_from), "%s", j->from);
    o->job_restart = (j->flags & ADDON_UPDATE_FLAG_RESTART) != 0U;
    o->job_received = j->received;
    o->job_total = j->total;
    o->job_attempt = j->attempt;
    snprintf(o->job_error, sizeof(o->job_error), "%s", j->error);
    snprintf(o->job_detail, sizeof(o->job_detail), "%s", j->detail);
    o->job_restart_needed = j->restart_needed;
}

esp_err_t adu_status_build(addon_update_status_t *out)
{
    /* addon_manager's copy of the installed add-ons: 8 x ~400 bytes in PSRAM,
       used under the lock only (one builder at a time) */
    static addon_info_t s_infos[ADDON_MAX] EXT_RAM_BSS_ATTR;
    const adu_config_t *cfg = adu_settings_config();
    const char *running = dev_status_manager_app_version();
    adu_source_t src;
    bool cell = false;
    size_t n;

    memset(out, 0, sizeof(*out));
    adu_source_now(&src);
    out->enabled = cfg->enabled;
    snprintf(out->channel, sizeof(out->channel), "%s", adu_channel_str(src.channel));
    snprintf(out->channel_from, sizeof(out->channel_from), "%s",
             (src.channel_from == ADU_FROM_OWN)        ? "own"
             : (src.channel_from == ADU_FROM_FIRMWARE) ? "firmware"
                                                       : "default");
    snprintf(out->cellular_policy, sizeof(out->cellular_policy), "wifi_only");
    snprintf(out->uplink, sizeof(out->uplink), "%s", adu_uplink(&cell));
    out->is_cellular = cell;
    out->busy_firmware = adu_firmware_busy();

    adu_lock();
    snprintf(out->list_url, sizeof(out->list_url), "%s", ADU->list_url);

    if (!src.have)
    {
        out->list_url[0] = '\0';
        snprintf(out->list_state, sizeof(out->list_state), "never");
    }
    else if (src.base_is_http)
    {
        snprintf(out->list_state, sizeof(out->list_state), "not_https");
    }
    else
    {
        snprintf(out->list_state, sizeof(out->list_state), "%s",
                 adu_list_state_str(ADU->list_state));

        if (out->list_url[0] == '\0')
        {
            (void)adu_list_url(src.base_url, CONFIG_WICAN_DEVICE_TYPE, out->list_url,
                               sizeof(out->list_url));
        }
    }

    out->list_dropped = ADU->list_valid ? ADU->list_dropped : 0U;
    out->list_addons = ADU->list_valid ? ADU->list.n_addons : 0U;
    fill_engine(out);

    n = addon_manager_list(s_infos, ADDON_MAX);

    for (size_t i = 0; i < n && out->n_installed < ADDON_MAX; i++)
    {
        if (s_infos[i].state == ADDON_STATE_REMOVED)
        {
            continue;       /* uninstalled: its slot is free after a restart */
        }

        addon_update_item_t *it = &out->installed[out->n_installed++];

        fill_item(it, &s_infos[i], &src, running);

        if (it->available && it->installable)
        {
            out->updates_available++;
        }
    }

    adu_unlock();
    return ESP_OK;
}
