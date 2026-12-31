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
 * @file addon_usb.h
 * @brief What an add-on may ask of the USB port (2026-12-31): the permission
 *        `usb.info` and the Berry module `usb` with usb.devices(). The pure
 *        words (addon_usb_core.c, host-tested) name the classes, speeds and
 *        endpoint kinds for numbers that are hard to read; the binding
 *        (addon_bind_usb.c) copies usb_eth_host's snapshot of the attached
 *        device into a list of maps. Read only, nothing is opened, and no serial
 *        number is ever given (the snapshot has none).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct bvm;

/** A word for a USB class code: "audio" (0x01), "cdc" (0x02 and 0x0A), "hid"
 *  (0x03), "printer" (0x07), "msc" (0x08), "hub" (0x09), "video" (0x0E),
 *  "wireless" (0xE0), "misc" (0xEF), "app" (0xFE), "vendor" (0xFF), else
 *  "other" (0x00 too). */
const char *addon_usb_class_word(uint8_t cls);

/** The word of a device: its own class's, or when that class is 0 (per
 *  interface) the class of its first interface (@p first_intf_class, 0 when it
 *  has none). */
const char *addon_usb_device_class_word(uint8_t dev_class, uint8_t first_intf_class);

/** A 16-bit ID as 4 lower case hex digits ("239a"); @p out holds 5. */
void addon_usb_hex4(uint16_t v, char out[5]);

/** A BCD version as text: 0x0200 is "2.00", 0x0110 is "1.10". */
void addon_usb_bcd_text(uint16_t bcd, char *out, size_t n);

/** CherryUSB's USB_SPEED_LOW (1), _FULL (2), _HIGH (3) as "low", "full",
 *  "high"; anything else "unknown". */
const char *addon_usb_speed_word(uint8_t speed);

/** "in" when bit 7 of an endpoint address is set, else "out". */
const char *addon_usb_ep_dir_word(uint8_t addr);

/** The transfer type in bits 0-1 of bmAttributes: "control", "iso", "bulk" or
 *  "interrupt". */
const char *addon_usb_ep_type_word(uint8_t attr);

/** @p count as the device says, at most @p cap: how many entries of a
 *  snapshot's array hold something. */
size_t addon_usb_shown(uint8_t count, size_t cap);

/** The `usb` module (permission usb.info), registered as the global `usb`. */
void addon_bind_usb_register(struct bvm *vm);
