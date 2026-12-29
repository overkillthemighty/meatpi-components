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
 * @file ble_manager_scan_core.c
 * @brief PURE: the scan arbiter's judgement (2026-12-28). Which request is
 *        refused, with what sentence and error code, and the controller's
 *        units. No stack: host-tested (test_scan.c). The arbiter itself,
 *        which talks to NimBLE, is ble_manager_scan.c.
 */
#include <stdio.h>
#include <string.h>

#include "ble_manager_private.h"

/* the sentences are the contract with the bindings: they pass them on */
#define S_OWNER   "a Bluetooth scan needs an owner name"
#define S_OFF     "Bluetooth is off (ble_manager.enabled)"
#define S_PROFILE "scanning needs the full or custom Bluetooth RAM profile " \
                  "with a scan cache (ble_manager.ble_ram_profile), then a restart"
#define S_ACTIVE  "active scanning is not available: passive only"
#define S_PARAMS  "scan interval_ms must be 20..10240 and window_ms 3..interval_ms"
#define S_BUSY    "another owner is scanning: one Bluetooth scan at a time"
#define S_SELF    "this owner is scanning already"
#define S_NO_ACT  "no free Bluetooth activity: a phone connection and " \
                  "advertising use them all"
#define S_READY   "Bluetooth is starting: try again in a moment"
#define S_STOP    "Bluetooth is stopping"
#define S_ALREADY "a scan is already running in the controller"
#define S_HBUSY   "Bluetooth is busy (a connection is being set up): try again " \
                  "in a moment"

blm_scan_verdict_t blm_scan_check(bool running, bool stopping,
                                  uint16_t scan_cache,
                                  const char *cur_owner, const char *owner,
                                  const ble_manager_scan_params_t *p,
                                  ble_manager_scan_params_t *out)
{
    ble_manager_scan_params_t r = { .dup_filter = true };

    if (p != NULL)
    {
        r = *p;
    }

    if (owner == NULL || owner[0] == '\0' ||
        strlen(owner) >= BLE_MANAGER_SCAN_OWNER_LEN)
    {
        return BLM_SCAN_E_OWNER;
    }

    if (!running)
    {
        return BLM_SCAN_E_OFF;
    }

    if (stopping)
    {
        return BLM_SCAN_E_STOPPING;
    }

    if (scan_cache == 0)
    {
        return BLM_SCAN_E_PROFILE;
    }

    if (r.active)
    {
        return BLM_SCAN_E_ACTIVE;
    }

    if (r.interval_ms == 0)
    {
        r.interval_ms = BLM_SCAN_DEFAULT_INTERVAL_MS;
    }

    if (r.window_ms == 0)
    {
        /* the default window, but never past a short interval */
        r.window_ms = (r.interval_ms < BLM_SCAN_DEFAULT_WINDOW_MS)
                      ? r.interval_ms : BLM_SCAN_DEFAULT_WINDOW_MS;
    }

    if (r.interval_ms < BLM_SCAN_INTERVAL_MIN_MS ||
        r.interval_ms > BLM_SCAN_INTERVAL_MAX_MS ||
        r.window_ms < BLM_SCAN_WINDOW_MIN_MS || r.window_ms > r.interval_ms)
    {
        return BLM_SCAN_E_PARAMS;
    }

    if (cur_owner != NULL && cur_owner[0] != '\0')
    {
        return (strcmp(cur_owner, owner) == 0) ? BLM_SCAN_E_SELF
                                               : BLM_SCAN_E_BUSY;
    }

    if (out != NULL)
    {
        *out = r;
    }

    return BLM_SCAN_OK;
}

const char *blm_scan_sentence(blm_scan_verdict_t v)
{
    switch (v)
    {
        case BLM_SCAN_E_OWNER:     return S_OWNER;
        case BLM_SCAN_E_OFF:       return S_OFF;
        case BLM_SCAN_E_PROFILE:   return S_PROFILE;
        case BLM_SCAN_E_ACTIVE:    return S_ACTIVE;
        case BLM_SCAN_E_PARAMS:    return S_PARAMS;
        case BLM_SCAN_E_BUSY:      return S_BUSY;
        case BLM_SCAN_E_SELF:      return S_SELF;
        case BLM_SCAN_E_NO_ACT:    return S_NO_ACT;
        case BLM_SCAN_E_NOT_READY: return S_READY;
        case BLM_SCAN_E_STOPPING:  return S_STOP;
        case BLM_SCAN_E_ALREADY:   return S_ALREADY;
        case BLM_SCAN_E_HOST_BUSY: return S_HBUSY;
        default:                   return "";
    }
}

void blm_scan_other_sentence(int rc, char *out, size_t cap)
{
    snprintf(out, cap, "the scan could not start (NimBLE error %d)", rc);
}

esp_err_t blm_scan_esp_err(blm_scan_verdict_t v)
{
    switch (v)
    {
        case BLM_SCAN_OK:          return ESP_OK;
        case BLM_SCAN_E_OWNER:
        case BLM_SCAN_E_PARAMS:    return ESP_ERR_INVALID_ARG;
        case BLM_SCAN_E_PROFILE:
        case BLM_SCAN_E_ACTIVE:    return ESP_ERR_NOT_SUPPORTED;
        case BLM_SCAN_E_NO_ACT:
        case BLM_SCAN_E_OTHER:     return ESP_FAIL;
        default:                   return ESP_ERR_INVALID_STATE;
    }
}

uint16_t blm_scan_units(uint16_t ms)
{
    return (uint16_t)(((uint32_t)ms * 8u) / 5u);    /* ms / 0.625 */
}

/* ---- the scan word ---------------------------------------------------------- */

uint32_t blm_scan_word_gen(uint32_t w)
{
    return w >> 1;
}

bool blm_scan_word_on(uint32_t w)
{
    return (w & 1u) != 0;
}

uint32_t blm_scan_word_start(uint32_t w)
{
    return BLM_SCAN_WORD(blm_scan_word_gen(w) + 1, true);
}

uint32_t blm_scan_word_stop(uint32_t w)
{
    return BLM_SCAN_WORD(blm_scan_word_gen(w) + 1, false);
}

bool blm_scan_word_accepts(uint32_t w, uint32_t gen)
{
    return blm_scan_word_on(w) && blm_scan_word_gen(w) == gen;
}

bool blm_scan_word_complete(uint32_t w, uint32_t gen, uint32_t *out)
{
    if (!blm_scan_word_on(w) || blm_scan_word_gen(w) != gen)
    {
        return false;
    }

    *out = BLM_SCAN_WORD(gen, false);
    return true;
}

blm_rpt_t blm_ext_report(uint8_t props, uint8_t data_status,
                         uint8_t legacy_type, uint16_t len,
                         uint8_t *event_type)
{
    if (data_status != BLM_DATA_COMPLETE)
    {
        return BLM_RPT_INCOMPLETE;
    }

    if (len > 31)
    {
        return BLM_RPT_TOO_LONG;
    }

    if ((props & BLM_PROP_LEGACY) != 0)
    {
        *event_type = legacy_type;
    }
    else if ((props & BLM_PROP_SCAN_RSP) != 0)
    {
        *event_type = 4;
    }
    else if ((props & BLM_PROP_DIRECT) != 0)
    {
        *event_type = 1;
    }
    else if ((props & BLM_PROP_CONN) != 0 && (props & BLM_PROP_SCAN) != 0)
    {
        *event_type = 0;
    }
    else
    {
        *event_type = ((props & BLM_PROP_SCAN) != 0) ? 2 : 3;
    }

    return BLM_RPT_OK;
}

uint32_t blm_scan_restart_delay(uint32_t *quick, uint32_t ran_ms)
{
    *quick = (ran_ms < 1000) ? *quick + 1 : 0;

    uint32_t d = 20;

    for (uint32_t i = 0; i < *quick && d < 2000; i++)
    {
        d *= 2;
    }

    return (d > 2000) ? 2000 : d;
}

bool blm_scan_log_due(int64_t *last_ms, int64_t now_ms)
{
    if (*last_ms != 0 && now_ms - *last_ms < 10000)
    {
        return false;
    }

    *last_ms = (now_ms > 0) ? now_ms : 1;
    return true;
}

