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
 * @file usb_eth_host_detail_core.c
 * @brief Pure part of the attached-device snapshot (2026-12-31).
 */
#include "usb_eth_host_detail_core.h"

#include <string.h>

void usb_eth_host_detail_str(char *dst, size_t n, const char *src)
{
    size_t i = 0;

    if (dst == NULL || n == 0)
    {
        return;
    }
    if (src != NULL)
    {
        for (; i + 1 < n && src[i] != '\0'; i++)
        {
            unsigned char c = (unsigned char)src[i];

            dst[i] = (c >= 0x20 && c <= 0x7e) ? (char)c : '?';
        }
    }
    dst[i] = '\0';
}

void usb_eth_host_detail_begin(usb_eth_host_device_detail_t *d,
                               uint16_t vid, uint16_t pid,
                               uint16_t bcd_usb, uint16_t bcd_device,
                               uint8_t dev_class, uint8_t dev_subclass,
                               uint8_t dev_protocol, uint8_t speed,
                               uint8_t configs, uint8_t interfaces,
                               const char *manufacturer, const char *product)
{
    memset(d, 0, sizeof(*d));
    d->vid = vid;
    d->pid = pid;
    d->bcd_usb = bcd_usb;
    d->bcd_device = bcd_device;
    d->dev_class = dev_class;
    d->dev_subclass = dev_subclass;
    d->dev_protocol = dev_protocol;
    d->speed = speed;
    d->configs = configs;
    d->interfaces = interfaces;
    d->more_interfaces = interfaces > USB_ETH_HOST_DETAIL_INTF;
    usb_eth_host_detail_str(d->manufacturer, sizeof(d->manufacturer),
                            manufacturer);
    usb_eth_host_detail_str(d->product, sizeof(d->product), product);
}

bool usb_eth_host_detail_add_intf(usb_eth_host_device_detail_t *d,
                                  uint8_t slot,
                                  uint8_t number, uint8_t alt, uint8_t cls,
                                  uint8_t subclass, uint8_t protocol,
                                  uint8_t endpoints,
                                  const usb_eth_host_ep_t *eps, uint8_t n_eps,
                                  const char *driver)
{
    usb_eth_host_intf_t *it;
    uint8_t i;
    uint8_t n;

    if (slot >= USB_ETH_HOST_DETAIL_INTF)
    {
        d->more_interfaces = true;
        return false;
    }
    it = &d->intf[slot];
    it->number = number;
    it->alt = alt;
    it->cls = cls;
    it->subclass = subclass;
    it->protocol = protocol;
    it->endpoints = endpoints;
    n = (eps == NULL) ? 0 : n_eps;
    if (n > USB_ETH_HOST_DETAIL_EP)
    {
        n = USB_ETH_HOST_DETAIL_EP;
    }
    if (n > endpoints)
    {
        n = endpoints;
    }
    for (i = 0; i < n; i++)
    {
        it->ep[i] = eps[i];
    }
    usb_eth_host_detail_str(it->driver, sizeof(it->driver), driver);
    return true;
}
