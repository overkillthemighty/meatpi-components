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
 * @file ha_webhooks_reduced_net.c
 * @brief 2026-12-24: whether this push is a reduced one. The WiFi side is
 *        wifi_manager_sta_on_network() with `reduced_networks`, as `networks`
 *        does it. `usb` means the uplink is a USB network adapter (the
 *        ESPNetLink in usb_rndis / usb_ncm mode, or any USB Ethernet):
 *        usb_host_manager raises DEV_STATUS_BIT_ETH_CONNECTED while that
 *        link has an address. The USB link is the uplink when that bit is
 *        set and the station is not connected, or the station is connected
 *        but the default route is a USB interface (prefer_usb_route:
 *        esp_netif_get_default_netif(), keys u0..u9 of usb_eth_host). No
 *        dependency on espnetlink_link or usb_host_manager.
 */
#include "esp_log.h"
#include "esp_netif.h"

#include "dev_status_manager.h"
#include "wifi_manager.h"

#include "ha_webhooks_private.h"

static const char *TAG = "ha_webhooks";

bool hw_reduced_eval(const hw_config_t *c)
{
    if (!hw_list_any(c->reduced_networks))
    {
        return false;
    }

    esp_netif_t *def = esp_netif_get_default_netif();
    bool usb = hw_usb_uplink(
        dev_status_manager_is_set(DEV_STATUS_BIT_ETH_CONNECTED),
        dev_status_manager_is_set(DEV_STATUS_BIT_STA_CONNECTED),
        def != NULL ? esp_netif_get_ifkey(def) : NULL);

    return hw_reduced_decide(c->reduced_networks,
                             wifi_manager_sta_on_network(c->reduced_networks),
                             usb);
}

bool hw_reduced_lap(const hw_config_t *c)
{
    static bool s_was; /* the poster task's alone */

    bool now = hw_reduced_eval(c);
    hw_red_move_t move = hw_reduced_step(&s_was, now);

    if (move == HW_RED_ENTERED)
    {
        ESP_LOGI(TAG, "on a reduced network: pushes carry %s, every %us",
                 hw_list_any(c->reduced_keys) ? "the chosen values"
                                              : "the status only",
                 (unsigned)hw_reduced_interval(true, c->interval_s,
                                               c->reduced_interval_s));
    }
    else if (move == HW_RED_LEFT)
    {
        ESP_LOGI(TAG, "left the reduced network: full pushes again");
    }

    if (hw_reduced_forces_resync(move))
    {
        hw_payload_resync(); /* Home Assistant drops its stale marks */
    }

    return now;
}
