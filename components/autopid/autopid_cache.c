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
 * @file autopid_cache.c
 * @brief The live parameter value cache: one slot per pooled parameter,
 *        lock-protected snapshots. The single source every output reads
 *        (API, CLI, ${autopid.data}, Phase-3 events).
 */
#include "autopid_private.h"
#include "autopid_ext_core.h"

#include <math.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"

typedef struct
{
    double  value;
    int64_t ts_us;
    bool    valid;
} ap_slot_t;

static ap_slot_t s_cache[AP_MAX_PARAMS] EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */

/* The generation of the tables whose parameters the slots hold (the
 * scheduler's count, ap_sched_t.gen), set with every clear, under s_lock.
 *
 * 2026-12-11: the poller copies a row, asks the car outside the core's lock
 * and stores the value when the reply is in. A table that arrived in between
 * (Apply Configuration, a profile import, a restore) cleared the slots, and
 * the late value was stored behind the clear: at the old row's position,
 * which may be another parameter of the new tables, judged by the old row's
 * limits; a parameter nobody answers kept it (bench: a filter on an ID
 * nobody sends showed the old table's value in 17 of 20 table changes). A
 * put now names the generation of its row and stores nothing when the slots
 * belong to other tables. */
static uint32_t s_gen;

/* External injected values (GPS etc., and a script's setvalue()): small,
 * name-keyed, config-agnostic. Shares s_lock with the slot cache. The table
 * logic (owner, expiry, refusals) is autopid_ext_core.c, 2026-12-16. */

static ap_ext_slot_t s_ext[AP_MAX_EXTERNAL] EXT_RAM_BSS_ATTR;

static const char *const TAG = "autopid";

void ap_cache_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }

    memset(s_cache, 0, sizeof(s_cache));
    memset(s_ext, 0, sizeof(s_ext));
}

void ap_cache_clear(uint32_t gen)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    memset(s_cache, 0, sizeof(s_cache));
    s_gen = gen;
    /* s_ext is NOT cleared: external samples (GPS) are config-independent,
     * a config reload must not blank the last known position */
    xSemaphoreGive(s_lock);
}

int ap_ext_put(const char *name, const char *unit, double value,
               uint8_t owner, int64_t ttl_us, const char *from,
               ap_ext_notify_t *out)
{
    if (name == NULL || name[0] == '\0')
    {
        return AP_EXT_ERR_FULL;
    }

    int64_t now = esp_timer_get_time();

    bool changed = false;

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int slot = ap_ext_table_put(s_ext, AP_MAX_EXTERNAL,
                                ap_settings_script_values_max(), name, unit,
                                value, owner, ttl_us, now, &changed);

    if (slot >= 0)
    {
        strlcpy(s_ext[slot].from, from != NULL ? from : "",
                sizeof(s_ext[slot].from));
        /* 2026-12-30: what the put owes the sink and the event */
        ap_ext_notify_t n;

        ap_ext_table_notify(&s_ext[slot], value, changed, now,
                            (int64_t)ap_core_min_event_interval_ms() * 1000, &n);

        if (out != NULL)
        {
            *out = n;
        }
    }

    xSemaphoreGive(s_lock);
    return slot;
}

int ap_ext_clear_from(const char *name, const char *from)
{
    if (name == NULL)
    {
        return AP_EXT_ERR_NOTFOUND;
    }

    int64_t now = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int rc = ap_ext_table_clear_from(s_ext, AP_MAX_EXTERNAL, name, now,
                                     from != NULL ? from : "");
    xSemaphoreGive(s_lock);
    return rc;
}

static bool is_cfg_name(const char *name, void *ctx)
{
    if (ap_cache_find((const ap_config_t *)ctx, name) < 0)
    {
        return false;
    }

    ESP_LOGW(TAG, "value %s (from a script or add-on) dropped: it is now a "
             "configured parameter", name);
    return true;
}

/* 2026-12-30: new tables may name a parameter a script or add-on already
 * holds a value under; the stale value would ride beside the polled one and
 * could not be refreshed (set refuses the name). */
int ap_ext_drop_shadowed(const ap_config_t *cfg)
{
    int64_t now = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    int n = ap_ext_table_drop_if(s_ext, AP_MAX_EXTERNAL, now, is_cfg_name,
                                 (void *)cfg);
    xSemaphoreGive(s_lock);
    return n;
}

/* a script value under the name of a configured parameter (set between the
 * check and the put, or left from before): the polled value wins */
static bool shadowed(const ap_config_t *cfg, int i)
{
    return s_ext[i].owner == AP_EXT_OWNER_SCRIPT &&
           ap_cache_find(cfg, s_ext[i].name) >= 0;
}

bool ap_ext_get(const char *name, double *value, int64_t *ts_us)
{
    if (name == NULL)
    {
        return false;
    }

    int64_t now = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);

    int i = ap_ext_table_find(s_ext, AP_MAX_EXTERNAL, name, now);

    if (i >= 0)
    {
        if (value != NULL)
        {
            *value = s_ext[i].value;
        }

        if (ts_us != NULL)
        {
            *ts_us = s_ext[i].ts_us;
        }
    }

    xSemaphoreGive(s_lock);
    return i >= 0;
}

bool ap_cache_put(uint32_t gen, uint16_t slot, double value, int64_t ts_us)
{
    if (slot >= AP_MAX_PARAMS)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    /* the same lock as the clear's: a put is either in front of the clear,
       which wipes it, or behind it, where it is known for an old one */
    bool ours = (gen == s_gen);

    if (ours)
    {
        s_cache[slot].value = value;
        s_cache[slot].ts_us = ts_us;
        s_cache[slot].valid = true;
    }

    xSemaphoreGive(s_lock);
    return ours;
}

bool ap_cache_get(uint16_t slot, double *value, int64_t *ts_us)
{
    if (slot >= AP_MAX_PARAMS)
    {
        return false;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    bool valid = s_cache[slot].valid;

    if (valid)
    {
        if (value != NULL)
        {
            *value = s_cache[slot].value;
        }

        if (ts_us != NULL)
        {
            *ts_us = s_cache[slot].ts_us;
        }
    }

    xSemaphoreGive(s_lock);
    return valid;
}

/** The LEGACY autopid_data shape: a flat {"Name": value} object of every
 *  parameter holding a valid sample. Caller owns the returned object. */
cJSON *ap_cache_snapshot(const ap_config_t *cfg)
{
    cJSON *out = cJSON_CreateObject();

    if (out == NULL)
    {
        return NULL;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (uint16_t i = 0; i < cfg->n_params; i++)
    {
        if (s_cache[i].valid)
        {
            cJSON_AddNumberToObject(out, cfg->params[i].name,
                                    s_cache[i].value);
        }
    }

    /* injected values (GPS etc.) ride the same autopid_data object */
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < AP_MAX_EXTERNAL; i++)
    {
        if (ap_ext_live(&s_ext[i], now) && !shadowed(cfg, i))
        {
            cJSON_AddNumberToObject(out, s_ext[i].name, s_ext[i].value);
        }
    }

    xSemaphoreGive(s_lock);
    return out;
}

/** Rich per-parameter listing for GET /api/autopid / the CLI. */
cJSON *ap_cache_detail(const ap_config_t *cfg)
{
    cJSON *arr = cJSON_CreateArray();

    if (arr == NULL)
    {
        return NULL;
    }

    xSemaphoreTake(s_lock, portMAX_DELAY);

    for (uint16_t i = 0; i < cfg->n_params; i++)
    {
        cJSON *p = cJSON_CreateObject();

        if (p == NULL)
        {
            break;
        }

        cJSON_AddStringToObject(p, "name", cfg->params[i].name);
        cJSON_AddStringToObject(p, "unit", cfg->params[i].unit);

        if (s_cache[i].valid)
        {
            cJSON_AddNumberToObject(p, "value", s_cache[i].value);
            cJSON_AddNumberToObject(p, "ts_us",
                                    (double)s_cache[i].ts_us);
        }
        else
        {
            cJSON_AddNullToObject(p, "value");
        }

        cJSON_AddItemToArray(arr, p);
    }

    /* external injected values (GPS etc.), listed like real params */
    int64_t now = esp_timer_get_time();

    for (int i = 0; i < AP_MAX_EXTERNAL; i++)
    {
        if (!ap_ext_live(&s_ext[i], now) || shadowed(cfg, i))
        {
            continue;
        }

        cJSON *p = cJSON_CreateObject();

        if (p == NULL)
        {
            break;
        }

        cJSON_AddStringToObject(p, "name", s_ext[i].name);
        cJSON_AddStringToObject(p, "unit", s_ext[i].unit);
        cJSON_AddNumberToObject(p, "value", s_ext[i].value);
        cJSON_AddNumberToObject(p, "ts_us", (double)s_ext[i].ts_us);
        cJSON_AddBoolToObject(p, "external", true);
        /* 2026-12-30: who set it, for the dashboard's label */
        const char *from = s_ext[i].from;

        if (s_ext[i].owner != AP_EXT_OWNER_SCRIPT)
        {
            cJSON_AddStringToObject(p, "source", "system");
        }
        else if (from[0] == '\0' || strcmp(from, "script") == 0)
        {
            cJSON_AddStringToObject(p, "source", "script");
        }
        else
        {
            cJSON_AddStringToObject(p, "source", "addon");
            cJSON_AddStringToObject(p, "addon", from);
        }

        cJSON_AddItemToArray(arr, p);
    }

    xSemaphoreGive(s_lock);
    return arr;
}

int ap_cache_find(const ap_config_t *cfg, const char *param)
{
    for (uint16_t i = 0; i < cfg->n_params; i++)
    {
        if (strcmp(cfg->params[i].name, param) == 0)
        {
            return i;
        }
    }

    return -1;
}
