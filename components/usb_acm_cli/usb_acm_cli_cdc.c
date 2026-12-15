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
 * @file usb_acm_cli_cdc.c
 * @brief The CherryUSB CDC-ACM class callbacks (moved out of usb_acm_cli.c
 *        2026-12-15 to keep that file within the 700-line limit): the
 *        class driver calls usbh_cdc_acm_run/stop (WEAK, overridden here)
 *        when an ACM interface enumerates or detaches; they hand the
 *        instance to the port glue (usb_acm_cli_port_attach/detach).
 */
#include <stdbool.h>

#include "esp_log.h"

#include "usbh_core.h"
#include "usbh_cdc_acm.h"

#include "usb_acm_cli_private.h"

static const char *TAG = "usb_acm_cli";

/* LINKER ANCHOR (2026-12-15). usbh_cdc_acm_run/stop below override WEAK no-ops
 * in CherryUSB's usbh_cdc_acm.c. This file sits in a static archive, and the
 * linker pulls an archive member only for a symbol somebody still misses: a
 * weak definition already satisfies the reference, so with nothing else
 * pointing at this object the strong overrides were never pulled and no
 * CDC-ACM device ever bound. usb_acm_cli_init() calls this empty function,
 * which makes the object a member the link needs; the strong symbols then
 * replace the weak ones. (WHOLE_ARCHIVE would pull every object of the
 * component for the same effect; one anchor is the smaller change.) */
void usb_acm_cli_cdc_link(void)
{
}

void usbh_cdc_acm_run(struct usbh_cdc_acm *cdc_acm_class)
{
    uint16_t vid = 0;
    uint16_t pid = 0;

    if (cdc_acm_class->hport != NULL)
    {
        vid = cdc_acm_class->hport->device_desc.idVendor;
        pid = cdc_acm_class->hport->device_desc.idProduct;
    }

    /* An ESP32-S3's ROM/bootloader USB-Serial-JTAG (303A:1001) is on the
     * pads for ~1.5 s after a power-on: the ESPNetLink's app detaches
     * it before its real composite device (303A:4007) enumerates. Never
     * bind it: the DTR/RTS line sequence below is exactly what resets
     * the chip (espnetlink-fw docs, 2026-08-23). */
    if (usb_acm_port_skip(USB_ACM_PORT_CDC_ACM, vid, pid))
    {
        ESP_LOGD(TAG, "ignoring ESP32 serial-JTAG (boot window)");
        return;
    }

    (void)usbh_cdc_acm_set_line_state(cdc_acm_class, true, true); /* DTR+RTS */
    usb_acm_cli_port_attach(USB_ACM_PORT_CDC_ACM, cdc_acm_class, vid, pid,
                            cdc_acm_class->intf);
}

void usbh_cdc_acm_stop(struct usbh_cdc_acm *cdc_acm_class)
{
    usb_acm_cli_port_detach(cdc_acm_class);
}
