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
 * @file usb_acm_cli_cp210x.c
 * @brief The CP210x USB-UART bridge as the serial port (2026-12-09).
 *
 * Many boards put a CP2102 between USB and their UART (Heltec LoRa 32 V3,
 * older ESP32 dev kits, GNSS modules), so they never bind as CDC-ACM.
 * With CONFIG_CHERRYUSB_HOST_CP210X the CherryUSB vendor driver claims
 * them (10C4:EA60) and calls usbh_cp210x_run/stop (WEAK, overridden
 * here); this file sets the line up and hands the instance to the same
 * port glue as CDC-ACM, so the RX task, the console, the `acm` endpoint
 * and the NMEA reader work unchanged. Cost: the driver's 64 B internal
 * control buffer and one class struct; this file adds none.
 *
 * Line state: 115200 8N1, then DTR and RTS asserted together in ONE
 * SET_MHS request, which is what a PC's serial open does. On the common
 * ESP32 auto-reset circuit (DTR/RTS cross-wired to EN/IO0) equal lines
 * hold the chip in run; driving them one at a time could pulse EN or
 * IO0, and that resets the board or holds it in its bootloader.
 */
#include "usb_acm_cli_private.h"

#include "sdkconfig.h"

#include "esp_log.h"

#if CONFIG_CHERRYUSB_HOST_CP210X

#include "usbh_core.h"
#include "usbh_cp210x.h"

static const char *TAG = "usb_acm_cli";

#define CP210X_BAUD 115200

void usbh_cp210x_run(struct usbh_cp210x *cls)
{
    if (cls == NULL || cls->hport == NULL)
    {
        return;
    }

    struct cdc_line_coding lc =
    {
        .dwDTERate = CP210X_BAUD,
        .bCharFormat = 0,   /* 1 stop bit */
        .bParityType = 0,   /* none */
        .bDataBits = 8,
    };

    if (usbh_cp210x_set_line_coding(cls, &lc) < 0 ||
        usbh_cp210x_set_line_state(cls, true, true) < 0)
    {
        /* a bridge that refuses its line setup is still read: it may
         * already sit at the rate the device talks */
        ESP_LOGW(TAG, "CP210x line setup refused; reading as it is");
    }

    usb_acm_cli_port_attach(USB_ACM_PORT_CP210X, cls,
                            cls->hport->device_desc.idVendor,
                            cls->hport->device_desc.idProduct, cls->intf);
}

void usbh_cp210x_stop(struct usbh_cp210x *cls)
{
    usb_acm_cli_port_detach(cls);
}

/* a claim's line(): the CDC line coding maps onto SET_LINE_CTL as it is
   (stop bits 0/1/2, parity 0..4), then DTR and RTS in one SET_MHS */
esp_err_t usb_acm_cli_cp210x_line(void *dev, struct cdc_line_coding *lc,
                                  bool dtr, bool rts)
{
    struct usbh_cp210x *cls = (struct usbh_cp210x *)dev;

    if (usbh_cp210x_set_line_coding(cls, lc) < 0)
    {
        return ESP_FAIL;
    }

    return (usbh_cp210x_set_line_state(cls, dtr, rts) < 0) ? ESP_FAIL : ESP_OK;
}

int usb_acm_cli_cp210x_in(void *dev, uint8_t *buf, uint32_t len,
                          uint32_t timeout_ms)
{
    return usbh_cp210x_bulk_in_transfer((struct usbh_cp210x *)dev, buf, len,
                                        timeout_ms);
}

int usb_acm_cli_cp210x_out(void *dev, uint8_t *buf, uint32_t len,
                           uint32_t timeout_ms)
{
    return usbh_cp210x_bulk_out_transfer((struct usbh_cp210x *)dev, buf, len,
                                         timeout_ms);
}

#else /* built without the driver: nothing ever attaches as CP210x */

esp_err_t usb_acm_cli_cp210x_line(void *dev, struct cdc_line_coding *lc,
                                  bool dtr, bool rts)
{
    (void)dev;
    (void)lc;
    (void)dtr;
    (void)rts;
    return ESP_ERR_NOT_SUPPORTED;
}

int usb_acm_cli_cp210x_in(void *dev, uint8_t *buf, uint32_t len,
                          uint32_t timeout_ms)
{
    (void)dev;
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return -1;
}

int usb_acm_cli_cp210x_out(void *dev, uint8_t *buf, uint32_t len,
                           uint32_t timeout_ms)
{
    (void)dev;
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return -1;
}

#endif
