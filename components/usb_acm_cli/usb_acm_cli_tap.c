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
 * @file usb_acm_cli_tap.c
 * @brief The public raw tap on the serial port (2026-12-09, for mesh_link).
 *
 * A component that speaks the attached device's own protocol (a mesh
 * radio's protobuf stream API) reads the port the way the `acm` bridge
 * endpoint's subscribers do and writes through the same TX lock, without
 * a bridge row and without the console switch (that switch is the
 * ESPNetLink console's; the tap's owner decides what it writes).
 */
#include "usb_acm_cli.h"

#include "usb_acm_cli_private.h"

static volatile int s_taps;

bool usb_acm_cli_tapped(void)
{
    return s_taps > 0;
}

/* tap and untap come from one owner's start/stop (boot context), so the
 * count needs no lock */
esp_err_t usb_acm_cli_tap(void *queue)
{
    esp_err_t err = usb_acm_cli_sub(queue, true);

    if (err == ESP_OK)
    {
        s_taps++;
    }
    return err;
}

esp_err_t usb_acm_cli_untap(void *queue)
{
    esp_err_t err = usb_acm_cli_sub(queue, false);

    if (err == ESP_OK && s_taps > 0)
    {
        s_taps--;
    }
    return err;
}

esp_err_t usb_acm_cli_tap_write(const uint8_t *data, size_t len)
{
    if (data == NULL && len > 0)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return usb_acm_cli_tx(data, len);
}
