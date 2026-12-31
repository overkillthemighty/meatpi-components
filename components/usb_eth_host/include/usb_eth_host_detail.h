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
 * @file usb_eth_host_detail.h
 * @brief The attached USB device in detail (2026-12-31): the types behind
 *        usb_eth_host_get_attached_detail(). Plain integers only, so the
 *        pure part (usb_eth_host_detail_core.c) builds on the host.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define USB_ETH_HOST_DETAIL_INTF 8
#define USB_ETH_HOST_DETAIL_EP   4

typedef struct
{
    uint8_t  addr;          /* bEndpointAddress (bit 7 = IN) */
    uint8_t  attr;          /* bmAttributes (transfer type in bits 0-1) */
    uint16_t max_packet;
} usb_eth_host_ep_t;

typedef struct
{
    uint8_t number, alt, cls, subclass, protocol;
    uint8_t endpoints;      /* bNumEndpoints as the device says */
    usb_eth_host_ep_t ep[USB_ETH_HOST_DETAIL_EP];  /* the first ones */
    char    driver[16];     /* CherryUSB class driver bound to it, "" = none */
} usb_eth_host_intf_t;

typedef struct
{
    uint16_t vid, pid, bcd_usb, bcd_device;
    uint8_t  dev_class, dev_subclass, dev_protocol;
    uint8_t  speed;          /* CherryUSB's USB_SPEED_* */
    uint8_t  configs;        /* bNumConfigurations */
    uint8_t  interfaces;     /* in the active configuration, as the device says */
    bool     more_interfaces;/* more than USB_ETH_HOST_DETAIL_INTF were cut */
    char     manufacturer[48];
    char     product[48];
    usb_eth_host_intf_t intf[USB_ETH_HOST_DETAIL_INTF];
} usb_eth_host_device_detail_t;

#ifdef __cplusplus
}
#endif
