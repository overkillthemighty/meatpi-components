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
 * @file usb_acm_port.c
 * @brief The per-chip rules of the serial port (pure, host-tested).
 */
#include "usb_acm_port.h"

#define PORT_ESPRESSIF_VID  0x303A
#define PORT_ESP_JTAG_PID   0x1001  /* ROM/bootloader USB-Serial-JTAG */

const char *usb_acm_port_word(usb_acm_port_kind_t kind)
{
    switch (kind)
    {
        case USB_ACM_PORT_CP210X:
            return "cp210x";
        case USB_ACM_PORT_CDC_ACM:
        default:
            return "cdc_acm";
    }
}

bool usb_acm_port_skip(usb_acm_port_kind_t kind, uint16_t vid, uint16_t pid)
{
    return kind == USB_ACM_PORT_CDC_ACM && vid == PORT_ESPRESSIF_VID &&
           pid == PORT_ESP_JTAG_PID;
}

bool usb_acm_port_takes_poll(usb_acm_port_kind_t kind, uint16_t vid,
                             uint16_t pid)
{
    return kind == USB_ACM_PORT_CDC_ACM && vid == PORT_ESPRESSIF_VID &&
           pid != PORT_ESP_JTAG_PID;
}
