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
 * @file usb_eth_host_device.c
 * @brief The attached USB device, whatever its class (2026-10-07): CherryUSB's
 *        mount / unmount hooks (MeatPi additions to the vendored core) record
 *        idVendor, idProduct, the device and first-interface classes and the
 *        product string, so the status surfaces can name a GNSS receiver
 *        bound as CDC-ACM or a memory stick nobody binds. Before this only
 *        the device behind an Ethernet driver had ids (`vid`/`pid`).
 *        2026-12-31: also a detailed snapshot (usb_eth_host_get_attached_detail:
 *        descriptors, interfaces, endpoints, bound class driver), read from
 *        the same hook, never with a new control transfer.
 */
#include "usb_eth_host.h"
#include "usb_eth_host_detail_core.h"

#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "usbh_core.h"

static const char *TAG = "usb_eth_host";

static usb_eth_host_device_t g_dev;
static volatile bool g_dev_present;

/* 2026-12-31: the detailed snapshot. Built in g_scratch (only the hub
 * thread runs the hooks, one at a time), then copied into g_detail inside
 * a short critical section; the query copies it out under the same lock. */
static usb_eth_host_device_detail_t g_scratch EXT_RAM_BSS_ATTR;  /* PSRAM: internal is scarce */
static usb_eth_host_device_detail_t g_detail EXT_RAM_BSS_ATTR;
static bool g_detail_present;
static portMUX_TYPE g_detail_lock = portMUX_INITIALIZER_UNLOCKED;

/* Record the active configuration's interfaces (altsetting 0, the one
 * the class drivers were connected with) from the hubport's parsed
 * descriptors. The class driver connect runs before the mount-done hook
 * (usbh_enumerate), so class_driver is already set here. */
static void record_interfaces(struct usbh_hubport *hport,
                              usb_eth_host_device_detail_t *d)
{
    uint8_t n = hport->config.config_desc.bNumInterfaces;

    if (n > CONFIG_USBHOST_MAX_INTERFACES)
    {
        n = CONFIG_USBHOST_MAX_INTERFACES;
    }
    for (uint8_t i = 0; i < n; i++)
    {
        const struct usbh_interface *intf = &hport->config.intf[i];
        const struct usb_interface_descriptor *id =
            &intf->altsetting[0].intf_desc;
        usb_eth_host_ep_t eps[USB_ETH_HOST_DETAIL_EP];
        uint8_t ne = id->bNumEndpoints;

        if (ne > CONFIG_USBHOST_MAX_ENDPOINTS)
        {
            ne = CONFIG_USBHOST_MAX_ENDPOINTS;
        }
        if (ne > USB_ETH_HOST_DETAIL_EP)
        {
            ne = USB_ETH_HOST_DETAIL_EP;
        }
        for (uint8_t e = 0; e < ne; e++)
        {
            const struct usb_endpoint_descriptor *ed =
                &intf->altsetting[0].ep[e].ep_desc;

            eps[e].addr = ed->bEndpointAddress;
            eps[e].attr = ed->bmAttributes;
            eps[e].max_packet = USB_GET_MAXPACKETSIZE(ed->wMaxPacketSize);
        }
        usb_eth_host_detail_add_intf(d, i, id->bInterfaceNumber,
                                     id->bAlternateSetting,
                                     id->bInterfaceClass,
                                     id->bInterfaceSubClass,
                                     id->bInterfaceProtocol,
                                     id->bNumEndpoints, eps, ne,
                                     intf->class_driver != NULL
                                         ? intf->class_driver->driver_name
                                         : NULL);
    }
}

static void record_detail(struct usbh_hubport *hport, const char *product)
{
    const struct usb_device_descriptor *dd = &hport->device_desc;

    /* The manufacturer string is read in usbh_enumerate into a buffer that
     * is reused for the serial number, and only the product is handed to
     * this hook: manufacturer stays "". The serial number is not recorded. */
    usb_eth_host_detail_begin(&g_scratch, dd->idVendor, dd->idProduct,
                              dd->bcdUSB, dd->bcdDevice, dd->bDeviceClass,
                              dd->bDeviceSubClass, dd->bDeviceProtocol,
                              hport->speed, dd->bNumConfigurations,
                              hport->config.config_desc.bNumInterfaces,
                              "", product);
    record_interfaces(hport, &g_scratch);
    portENTER_CRITICAL(&g_detail_lock);
    g_detail = g_scratch;
    g_detail_present = true;
    portEXIT_CRITICAL(&g_detail_lock);
}

void usbh_device_mount_done_callback(struct usbh_hubport *hport,
                                     const char *product)
{
    usb_eth_host_device_t d;

    memset(&d, 0, sizeof(d));
    if (hport == NULL)
    {
        return;
    }
    d.vid = hport->device_desc.idVendor;
    d.pid = hport->device_desc.idProduct;
    d.dev_class = hport->device_desc.bDeviceClass;
    d.interfaces = hport->config.config_desc.bNumInterfaces;
    if (d.interfaces > 0)
    {
        d.intf_class = hport->config.intf[0].altsetting[0].intf_desc.bInterfaceClass;
    }
    if (product != NULL)
    {
        strncpy(d.product, product, sizeof(d.product) - 1);
    }

    record_detail(hport, product);
    g_dev = d;
    g_dev_present = true;
    ESP_LOGI(TAG, "USB device %04x:%04x (class %02x, interface class %02x, "
             "%u interfaces) '%s'", d.vid, d.pid, d.dev_class, d.intf_class,
             d.interfaces, d.product);
}

void usbh_device_unmount_done_callback(struct usbh_hubport *hport)
{
    (void)hport;
    g_dev_present = false;
    portENTER_CRITICAL(&g_detail_lock);
    g_detail_present = false;
    portEXIT_CRITICAL(&g_detail_lock);
}

bool usb_eth_host_get_attached_device(usb_eth_host_device_t *out)
{
    if (!g_dev_present)
    {
        return false;
    }
    if (out != NULL)
    {
        *out = g_dev;
    }
    return true;
}

bool usb_eth_host_get_attached_detail(usb_eth_host_device_detail_t *out)
{
    bool present;

    portENTER_CRITICAL(&g_detail_lock);
    present = g_detail_present;
    if (present && out != NULL)
    {
        *out = g_detail;
    }
    portEXIT_CRITICAL(&g_detail_lock);
    return present;
}
