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
 * @file ble_manager_scan_stub.c
 * @brief The scan arbiter on the Bluedroid backend (2026-12-28): there is
 *        none, every start is refused. The product runs NimBLE.
 */
#include <string.h>

#include "ble_manager_private.h"

void blm_scan_init(void)
{
}

void blm_scan_stack_down(void)
{
}

void blm_scan_stack_up(void)
{
}

void blm_scan_host_reset(void)
{
}

void blm_scan_host_synced(void)
{
}

bool blm_gatt_synced(void)
{
    return true;
}

bool blm_gatt_on_host_task(void)
{
    return false;
}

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
    return "scanning needs the NimBLE backend";
}
