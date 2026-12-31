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
 * @file addon_usb_core.c
 * @brief PURE: the words for the numbers of a USB device's descriptors
 *        (2026-12-31, `usb.devices()`). Host-tested.
 */
#include "addon_usb.h"

#include <stdio.h>

const char *addon_usb_class_word(uint8_t cls)
{
    switch (cls)
    {
        case 0x01: return "audio";
        case 0x02: return "cdc";
        case 0x0A: return "cdc";        /* CDC data */
        case 0x03: return "hid";
        case 0x07: return "printer";
        case 0x08: return "msc";
        case 0x09: return "hub";
        case 0x0E: return "video";
        case 0xE0: return "wireless";
        case 0xEF: return "misc";
        case 0xFE: return "app";
        case 0xFF: return "vendor";
        default:   return "other";
    }
}

const char *addon_usb_device_class_word(uint8_t dev_class, uint8_t first_intf_class)
{
    return addon_usb_class_word(dev_class != 0 ? dev_class : first_intf_class);
}

void addon_usb_hex4(uint16_t v, char out[5])
{
    static const char HEX[] = "0123456789abcdef";

    out[0] = HEX[(v >> 12) & 15];
    out[1] = HEX[(v >> 8) & 15];
    out[2] = HEX[(v >> 4) & 15];
    out[3] = HEX[v & 15];
    out[4] = '\0';
}

void addon_usb_bcd_text(uint16_t bcd, char *out, size_t n)
{
    snprintf(out, n, "%x.%02x", (unsigned)(bcd >> 8), (unsigned)(bcd & 0xff));
}

const char *addon_usb_speed_word(uint8_t speed)
{
    switch (speed)
    {
        case 1:  return "low";
        case 2:  return "full";
        case 3:  return "high";
        default: return "unknown";
    }
}

const char *addon_usb_ep_dir_word(uint8_t addr)
{
    return (addr & 0x80) != 0 ? "in" : "out";
}

const char *addon_usb_ep_type_word(uint8_t attr)
{
    static const char *const TYPES[4] = { "control", "iso", "bulk", "interrupt" };

    return TYPES[attr & 3];
}

size_t addon_usb_shown(uint8_t count, size_t cap)
{
    return count < cap ? count : cap;
}
