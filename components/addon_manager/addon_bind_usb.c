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
 * @file addon_bind_usb.c
 * @brief The Berry module `usb` (2026-12-31; permission `usb.info`, the words
 *        addon_usb_core.c):
 *
 *   usb.devices() -> list      what is attached to the USB port: [] or one map
 *                      {vid, pid, class, subclass, protocol, class_name, usb,
 *                      version, speed, configs, manufacturer, product,
 *                      interfaces: [{number, alt, class, subclass, protocol,
 *                      class_name, endpoints, ep: [{addr, dir, type,
 *                      max_packet}], driver}], more_interfaces}
 *
 * A copy of what usb_eth_host read when the device was mounted: no USB
 * traffic, nothing opened, no serial number (the snapshot has none). The
 * interfaces and endpoints are the first ones the snapshot keeps (8 and 4 each);
 * `endpoints` is the device's own count, `more_interfaces` says some were cut.
 */
#include "addon_usb.h"

#include <string.h>

#include "berry.h"
#include "usb_eth_host.h"

/* the key and value are on the stack top, the map's data at -3 */
static void kv_done(bvm *vm)
{
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

static void put_str(bvm *vm, const char *k, const char *v)
{
    be_pushstring(vm, k);
    be_pushstring(vm, v);
    kv_done(vm);
}

static void put_int(bvm *vm, const char *k, int v)
{
    be_pushstring(vm, k);
    be_pushint(vm, (bint)v);
    kv_done(vm);
}

static void put_bool(bvm *vm, const char *k, bool v)
{
    be_pushstring(vm, k);
    be_pushbool(vm, v);
    kv_done(vm);
}

/* the map left on the stack */
static void push_ep(bvm *vm, const usb_eth_host_ep_t *ep)
{
    be_newobject(vm, "map");
    put_int(vm, "addr", ep->addr);
    put_str(vm, "dir", addon_usb_ep_dir_word(ep->addr));
    put_str(vm, "type", addon_usb_ep_type_word(ep->attr));
    put_int(vm, "max_packet", ep->max_packet);
    be_pop(vm, 1);
}

static void push_intf(bvm *vm, const usb_eth_host_intf_t *it)
{
    be_newobject(vm, "map");
    put_int(vm, "number", it->number);
    put_int(vm, "alt", it->alt);
    put_int(vm, "class", it->cls);
    put_int(vm, "subclass", it->subclass);
    put_int(vm, "protocol", it->protocol);
    put_str(vm, "class_name", addon_usb_class_word(it->cls));
    put_int(vm, "endpoints", it->endpoints);
    be_pushstring(vm, "ep");
    be_newobject(vm, "list");

    size_t n = addon_usb_shown(it->endpoints, USB_ETH_HOST_DETAIL_EP);

    for (size_t i = 0; i < n; i++)
    {
        push_ep(vm, &it->ep[i]);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    kv_done(vm);
    put_str(vm, "driver", it->driver);
    be_pop(vm, 1);
}

static void push_device(bvm *vm, const usb_eth_host_device_detail_t *d)
{
    char text[8];
    size_t n = addon_usb_shown(d->interfaces, USB_ETH_HOST_DETAIL_INTF);

    be_newobject(vm, "map");
    addon_usb_hex4(d->vid, text);
    put_str(vm, "vid", text);
    addon_usb_hex4(d->pid, text);
    put_str(vm, "pid", text);
    put_int(vm, "class", d->dev_class);
    put_int(vm, "subclass", d->dev_subclass);
    put_int(vm, "protocol", d->dev_protocol);
    put_str(vm, "class_name",
            addon_usb_device_class_word(d->dev_class, n > 0 ? d->intf[0].cls : 0));
    addon_usb_bcd_text(d->bcd_usb, text, sizeof(text));
    put_str(vm, "usb", text);
    addon_usb_bcd_text(d->bcd_device, text, sizeof(text));
    put_str(vm, "version", text);
    put_str(vm, "speed", addon_usb_speed_word(d->speed));
    put_int(vm, "configs", d->configs);
    /* no manufacturer: CherryUSB does not keep it, and "" would read as "none" */
    put_str(vm, "product", d->product);
    be_pushstring(vm, "interfaces");
    be_newobject(vm, "list");

    for (size_t i = 0; i < n; i++)
    {
        push_intf(vm, &d->intf[i]);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    kv_done(vm);
    put_bool(vm, "more_interfaces", d->more_interfaces);
    be_pop(vm, 1);
}

static int m_devices(bvm *vm)
{
    usb_eth_host_device_detail_t d;

    be_newobject(vm, "list");

    if (usb_eth_host_get_attached_detail(&d))
    {
        push_device(vm, &d);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    be_return(vm);
}

void addon_bind_usb_register(bvm *vm)
{
    be_newmodule(vm);
    be_setname(vm, -1, "usb");
    be_pushntvfunction(vm, m_devices);
    be_setmember(vm, -2, "devices");
    be_pop(vm, 1);
    be_setglobal(vm, "usb");
    be_pop(vm, 1);
}
