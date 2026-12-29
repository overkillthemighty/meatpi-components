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
 * @file ble_manager_off.c
 * @brief ble_manager in a build without Bluetooth (CONFIG_BT_ENABLED=n,
 *        2026-12-28): the few calls other components make (addon_manager's
 *        `ble` module) answer "Bluetooth is not in this build", so they
 *        link and need no #if of their own.
 */
#include "ble_manager.h"

#include <string.h>

#define NOT_HERE "Bluetooth is not in this build"

esp_err_t ble_manager_scan_start(const char *owner,
                                 const ble_manager_scan_params_t *p,
                                 ble_manager_adv_cb_t cb, void *ctx)
{
    (void)owner;
    (void)p;
    (void)cb;
    (void)ctx;
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t ble_manager_scan_stop(const char *owner)
{
    (void)owner;
    return ESP_OK;
}

bool ble_manager_scanning(char *owner, size_t len)
{
    if (owner != NULL && len > 0)
    {
        owner[0] = '\0';
    }

    return false;
}

uint32_t ble_manager_scan_restarts(void)
{
    return 0;
}

uint32_t ble_manager_scan_ext_dropped(void)
{
    return 0;
}

const char *ble_manager_scan_error(void)
{
    return NOT_HERE;
}

bool ble_manager_is_running(void)
{
    return false;
}

bool ble_manager_is_ready(void)
{
    return false;
}

const char *ble_manager_ram_profile(void)
{
    return "lean";
}

void ble_manager_set_state_cb(ble_manager_state_cb_t cb)
{
    (void)cb;
}

void ble_manager_set_scan_users_cb(ble_manager_scan_users_fn fn)
{
    (void)fn;
}

bool ble_manager_is_connected(void)
{
    return false;
}

bool ble_manager_is_secured(void)
{
    return false;
}

bool ble_manager_pairing_is_enabled(void)
{
    return false;
}
