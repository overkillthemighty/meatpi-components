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
 * @file usb_eth_host_detail_core.h
 * @brief Pure filling of usb_eth_host_device_detail_t (2026-12-31): string
 *        sanitising and the cut at 8 interfaces / 4 endpoints. No ESP-IDF,
 *        no CherryUSB: host-tested.
 */
#pragma once

#include <stddef.h>

#include "usb_eth_host_detail.h"

/* Copy src into dst (size n): printable ASCII kept, any other byte '?',
 * cut to n-1 characters, always NUL-terminated. src NULL gives "". */
void usb_eth_host_detail_str(char *dst, size_t n, const char *src);

/* Start a snapshot from the device descriptor fields. `interfaces` is
 * bNumInterfaces as the device says; more_interfaces is set when it is
 * above USB_ETH_HOST_DETAIL_INTF. The serial number is never an input. */
void usb_eth_host_detail_begin(usb_eth_host_device_detail_t *d,
                               uint16_t vid, uint16_t pid,
                               uint16_t bcd_usb, uint16_t bcd_device,
                               uint8_t dev_class, uint8_t dev_subclass,
                               uint8_t dev_protocol, uint8_t speed,
                               uint8_t configs, uint8_t interfaces,
                               const char *manufacturer, const char *product);

/* Store one interface (altsetting as parsed) in slot `slot` (the caller
 * counts 0, 1, 2 ...). `eps` holds n_eps parsed
 * endpoints (may be NULL when 0); `endpoints` is bNumEndpoints as the
 * device says. The first USB_ETH_HOST_DETAIL_EP are copied. `driver` may be
 * NULL ("none"), else cut to 15 characters. Returns false when slot is
 * not below USB_ETH_HOST_DETAIL_INTF (more_interfaces is then set). */
bool usb_eth_host_detail_add_intf(usb_eth_host_device_detail_t *d,
                                  uint8_t slot,
                                  uint8_t number, uint8_t alt, uint8_t cls,
                                  uint8_t subclass, uint8_t protocol,
                                  uint8_t endpoints,
                                  const usb_eth_host_ep_t *eps, uint8_t n_eps,
                                  const char *driver);
