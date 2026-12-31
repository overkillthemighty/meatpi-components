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
 * @file addon_update_check.c
 * @brief The check runner on the component's task (2026-12-30): resolve the
 *        source, ask for the list (the ETag when there is one), parse it into
 *        the state's view and settle the schedule. A 404 is `no_list` and the
 *        check counts as ok; a failed check keeps the last good list and asks
 *        again in 30 minutes. adu_refresh_list() is the work without the job: the
 *        install job (addon_update_job.c, phase 3) reads the list again with it.
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

static const char *TAG = ADU_TAG;

/** A list read's end, under the lock: the outcome and the schedule. */
static void settle(const adu_outcome_t *o)
{
    ADU->check.ok = o->ok;
    snprintf(ADU->check.error, sizeof(ADU->check.error), "%s", o->error);
    ADU->list_state = o->state;

    /* any read of the list satisfies the schedule: the next one after the
       interval, or half an hour after a failure */
    ADU->next_check_us = esp_timer_get_time() +
                         (o->ok ? adu_jittered_interval_us()
                                : (int64_t)ADU_RETRY_FAIL_S * 1000000);
}

/** The list into the view, under the lock. @p o receives the outcome. A refused
 *  list leaves the last good one (and its ETag) as it was (2026-12-30): it is
 *  parsed into a scratch list of the task's own first. */
static void take_list(const adu_fetch_result_t *r, const adu_source_t *src,
                      adu_outcome_t *o)
{
    static adu_list_t scratch EXT_RAM_BSS_ATTR;     /* ~43 KB, the task's alone */
    char why[48];
    adu_parse_rc_t rc = adu_list_replace(&ADU->list, &scratch, r->body, r->len,
                                         CONFIG_WICAN_DEVICE_TYPE, why, sizeof(why));

    if (rc == ADU_PARSE_OK)
    {
        ADU->list_valid = true;
        ADU->list_dropped = ADU->list.dropped;
        snprintf(ADU->etag, sizeof(ADU->etag), "%s", r->etag);
        snprintf(ADU->list_base, sizeof(ADU->list_base), "%s", src->base_url);
        adu_outcome_from_fetch("", o);
        ESP_LOGI(TAG, "the add-on list has %u add-on(s)%s", (unsigned)ADU->list.n_addons,
                 ADU->list.dropped ? " (some releases left out as malformed)" : "");
        return;
    }

    if (strcmp(ADU->list_base, src->base_url) != 0)
    {
        /* the held list came from another address: it is not this server's */
        memset(&ADU->list, 0, sizeof(ADU->list));
        ADU->list_valid = false;
        ADU->list_dropped = 0;
        ADU->etag[0] = '\0';
    }

    adu_outcome_from_fetch(adu_parse_code(rc), o);
    ESP_LOGW(TAG, "the add-on list was refused: %s (%s)", adu_parse_code(rc), why);
}

void adu_refresh_list(adu_outcome_t *o)
{
    adu_fetch_result_t r;
    adu_source_t src;
    char etag[64];
    char url[ADDON_UPDATE_URL_LEN];
    esp_err_t err;

    adu_source_now(&src);
    adu_lock();
    snprintf(etag, sizeof(etag), "%s", ADU->etag);
    adu_unlock();

    memset(&r, 0, sizeof(r));
    url[0] = '\0';

    if (!src.have)
    {
        snprintf(r.code, sizeof(r.code), "no_source");
        err = ESP_ERR_NOT_FOUND;
    }
    else if (!adu_list_url(src.base_url, CONFIG_WICAN_DEVICE_TYPE, url, sizeof(url)))
    {
        snprintf(r.code, sizeof(r.code), "bad_url");
        err = ESP_ERR_INVALID_ARG;
    }
    else if (src.base_is_http)
    {
        /* said once at the start (the settings), not at every check */
        snprintf(r.code, sizeof(r.code), "not_https");
        err = ESP_ERR_NOT_ALLOWED;
    }
    else
    {
        err = adu_fetch_list(url, src.cert_set, etag, &r);

        if (err != ESP_OK && strcmp(r.code, "not_found") != 0)
        {
            ESP_LOGW(TAG, "the add-on list could not be read: %s (%s, status %d)",
                     r.code, esp_err_to_name(err), r.status);
        }
    }

    adu_lock();
    ADU->check.checked = true;
    ADU->check.count++;
    ADU->check.mono_us = esp_timer_get_time();
    ADU->check.time = (int64_t)time(NULL);
    ADU->check.etag_hit = false;
    snprintf(ADU->list_url, sizeof(ADU->list_url), "%s", url);

    if (ADU->check.time < 1600000000LL)
    {
        ADU->check.time = 0;
    }

    if (err == ESP_OK && r.etag_hit)
    {
        /* 304: the list we hold stands (a 304 against a list we lost is
           asked again whole) */
        adu_outcome_from_fetch(ADU->list_valid ? "" : "etag_without_list", o);
        ADU->check.etag_hit = ADU->list_valid;

        if (!ADU->list_valid)
        {
            ADU->etag[0] = '\0';
        }
    }
    else if (err == ESP_OK)
    {
        take_list(&r, &src, o);
    }
    else
    {
        adu_outcome_from_fetch(r.code[0] ? r.code : "fetch_failed", o);

        if (o->state == ADU_LIST_NO_LIST)
        {
            /* the repository has no list (any more): nothing stale is shown */
            memset(&ADU->list, 0, sizeof(ADU->list));
            ADU->list_valid = false;
            ADU->list_dropped = 0;
            ADU->etag[0] = '\0';
        }
    }

    heap_caps_free(r.body);
    settle(o);
    adu_unlock();
}

void adu_run_check(uint32_t job_id)
{
    adu_outcome_t o;

    adu_lock();

    if (ADU->check_queued == job_id)
    {
        ADU->check_queued = 0U;   /* 2026-12-30: taken from the queue */
    }

    if (ADU->job.active && ADU->job.install)
    {
        /* an install was asked for while this check waited in the queue: the
           job is not ours to overwrite, and it reads the list itself */
        adu_unlock();
        return;
    }

    memset(&ADU->job, 0, sizeof(ADU->job));
    ADU->job.active = true;
    ADU->job.id = job_id;
    ADU->job.state = ADDON_UPDATE_JOB_CHECKING;
    adu_unlock();

    adu_refresh_list(&o);

    adu_lock();
    ADU->job.state = ADDON_UPDATE_JOB_IDLE;
    ADU->job.active = false;
    adu_unlock();
    adu_notify();
}
