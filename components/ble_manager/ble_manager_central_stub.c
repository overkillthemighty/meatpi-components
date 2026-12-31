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
 * @file ble_manager_central_stub.c
 * @brief The central (2026-12-30) without NimBLE: a build without Bluetooth
 *        (ble_manager_off.c's world) or with the Bluedroid backend, where
 *        every connect is refused and the hooks of the rest of ble_manager do
 *        nothing, so that callers link and need no #if of their own.
 */
#include <string.h>

#include "sdkconfig.h"

#include "ble_manager_central_private.h"

#if CONFIG_BT_ENABLED
#define WHY "Bluetooth connections need the NimBLE backend"
#else
#define WHY "Bluetooth is not in this build"
#endif

static void stub_why(char *why)
{
    if (why != NULL)
    {
        strlcpy(why, WHY, BLE_MANAGER_CENTRAL_WHY);
    }
}

esp_err_t ble_manager_central_connect(const char *owner, const ble_manager_peer_t *p,
                                      uint16_t timeout_ms, uint16_t mtu,
                                      ble_manager_cev_cb_t cb, void *ctx,
                                      uint8_t *link_out, char *why)
{
    (void)owner;
    (void)p;
    (void)timeout_ms;
    (void)mtu;
    (void)cb;
    (void)ctx;
    (void)link_out;
    stub_why(why);
    return ESP_ERR_NOT_SUPPORTED;
}

esp_err_t ble_manager_central_disconnect(const char *owner, uint8_t link, char *why)
{
    (void)owner;
    (void)link;
    stub_why(why);
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ble_manager_central_read(const char *owner, uint8_t link, const uint8_t svc[16],
                                   const uint8_t chr[16], uint32_t *op_out, char *why)
{
    (void)owner;
    stub_why(why);
    (void)link;
    (void)svc;
    (void)chr;
    (void)op_out;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ble_manager_central_discover(const char *owner, uint8_t link, uint32_t *op_out,
                                       char *why)
{
    (void)owner;
    stub_why(why);
    (void)link;
    (void)op_out;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ble_manager_central_write(const char *owner, uint8_t link, const uint8_t svc[16],
                                    const uint8_t chr[16], const uint8_t *d,
                                    size_t n, bool response, uint32_t *op_out, char *why)
{
    (void)owner;
    stub_why(why);
    (void)link;
    (void)svc;
    (void)chr;
    (void)d;
    (void)n;
    (void)response;
    (void)op_out;
    return ESP_ERR_INVALID_STATE;
}

esp_err_t ble_manager_central_subscribe(const char *owner, uint8_t link, const uint8_t svc[16],
                                        const uint8_t chr[16], bool on,
                                        uint32_t *op_out, char *why)
{
    (void)owner;
    stub_why(why);
    (void)link;
    (void)svc;
    (void)chr;
    (void)on;
    (void)op_out;
    return ESP_ERR_INVALID_STATE;
}

void ble_manager_central_end_owner(const char *owner)
{
    (void)owner;
}

size_t ble_manager_central_links(const char *owner)
{
    (void)owner;
    return 0;
}

const char *ble_manager_central_error_text(int status)
{
    (void)status;
    return "";
}

void blm_central_stack_up(void)
{
}

void blm_central_stack_down(void)
{
}

void blm_central_host_reset(void)
{
}

void blm_central_host_stopped(void)
{
}

size_t blm_central_snapshot(blm_central_info_t *out, size_t max)
{
    (void)out;
    (void)max;
    return 0;
}
