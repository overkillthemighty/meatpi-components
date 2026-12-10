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
 * @file usb_acm_port.h
 * @brief Which USB serial chip is behind the port, and what each one is
 *        allowed (pure, host-tested).
 *
 * The port is one serial stream whatever the chip: a CDC-ACM device (a
 * GNSS receiver, the ESPNetLink, an nRF52840 radio) or a vendor USB-UART
 * bridge (CP210x today). The RX task, the console, the `acm` bridge
 * endpoint and the NMEA reader sit above it and never ask which chip it
 * is; only attach and the bulk transfers do (2026-12-09).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

typedef enum
{
    USB_ACM_PORT_CDC_ACM = 0,   /* the class driver: any CDC-ACM device  */
    USB_ACM_PORT_CP210X,        /* Silicon Labs USB-UART bridge (vendor) */
} usb_acm_port_kind_t;

/** "cdc_acm" / "cp210x": the `/api/usb/acm` `port` word. */
const char *usb_acm_port_word(usb_acm_port_kind_t kind);

/** The ESP32-S3 ROM/bootloader USB-Serial-JTAG (303A:1001): never bound,
 *  the DTR/RTS sequence at attach is exactly what resets that chip. */
bool usb_acm_port_skip(usb_acm_port_kind_t kind, uint16_t vid, uint16_t pid);

/** Whether the ESPNetLink console poll (`gps -p -j` every 5 s) may talk to
 *  this device: an Espressif-VID CDC-ACM device only. Anything else (a
 *  USB-UART bridge, another vendor's radio) never gets the dongle's
 *  commands written into its stream. */
bool usb_acm_port_takes_poll(usb_acm_port_kind_t kind, uint16_t vid,
                             uint16_t pid);
