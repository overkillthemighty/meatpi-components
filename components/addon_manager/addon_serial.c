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
 * @file addon_serial.c
 * @brief The serial port of an add-on (permission `serial` or
 *        `serial:VID:PID`), taken through usb_acm_cli's claim: the open
 *        and its checks, the USB tasks' side, and addon_run's deliveries.
 *        The bindings are addon_bind_serial.c.
 *
 * One add-on holds the port at a time. The USB RX task writes what it
 * reads into the holder's stream buffer (addon_sbuf.c: PSRAM, charged to
 * the add-on) and posts one SERIAL message however many chunks came;
 * addon_run delivers 1 KB at most a call. A port is good until it is
 * closed, its device goes (on_close("detached")) or the add-on stops
 * (given back, nothing called: its VM goes).
 *
 * An exception in a serial callback (on_data, on_close, on_attach) is
 * counted (serial_errors in GET /api/addons) and logged, and the add-on
 * goes on: frames from a device must not be able to crash it three times
 * and turn it off. Running past its time limit or its memory still stops
 * it.
 */
#include "addon_manager_private.h"
#include "addon_sbuf.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"

#include "berry.h"
#include "usb_acm_cli.h"

static const char *TAG = "addon_manager";

/* not an identifier: no add-on can name it */
const char ADDON_SERIAL_MAP[] = ".addon serial";    /* data, close, attach */

#define WRITE_WAIT_MS   100
#define DELIVERIES      8           /* a pass of addon_run at most        */

typedef struct
{
    addon_sbuf_t sb;
    uint8_t      chunk[ADDON_SERIAL_CHUNK];     /* addon_run's copy       */
} port_t;

typedef struct
{
    int          n;
    bool         gap;
    uint32_t     dropped;
    int64_t      t_ms;
    const char  *reason;            /* on_close                           */
    bool         attach;            /* on_attach                          */
} delivery_t;

/* addon_run only, but for the two flags the USB tasks set */
static port_t *s_port EXT_RAM_BSS_ATTR;
static uint8_t s_owner EXT_RAM_BSS_ATTR;            /* slot + 1, 0: none  */
static uint32_t s_gen EXT_RAM_BSS_ATTR;             /* the port's number  */
static char s_name[USB_ACM_OWNER_LEN] EXT_RAM_BSS_ATTR;
static addon_line_t s_line EXT_RAM_BSS_ATTR;
static addon_txrate_t s_tx EXT_RAM_BSS_ATTR;
static uint32_t s_seen EXT_RAM_BSS_ATTR;            /* attaches told      */
static bool s_posted EXT_RAM_BSS_ATTR;              /* a message waits    */
static bool s_detached EXT_RAM_BSS_ATTR;            /* the device went    */

/* ---- the USB tasks' side: never blocks ------------------------------------ */

static void post(void)
{
    if (!__atomic_exchange_n(&s_posted, true, __ATOMIC_ACQ_REL))
    {
        addon_wake_serial();
    }
}

static size_t port_rx(const uint8_t *data, size_t len, bool gap,
                      uint32_t dropped, int64_t t_ms, void *ctx)
{
    /* the device went: what comes now is a new device's, not this port's
       (taken and thrown away: no drops to tell) */
    if (__atomic_load_n(&s_detached, __ATOMIC_ACQUIRE))
    {
        return len;
    }

    size_t n = addon_sbuf_put(&((port_t *)ctx)->sb, data, len, gap, dropped,
                              t_ms);

    post();
    return n;
}

static void port_detached(void *ctx)
{
    (void)ctx;
    __atomic_store_n(&s_detached, true, __ATOMIC_RELEASE);
    post();
}

static const usb_acm_owner_t OPS = { port_rx, port_detached, NULL };

/* ---- the port ---------------------------------------------------------- */

static bool mine(const addon_slot_t *s)
{
    return s_port != NULL && s_owner == addon_slot_index(s) + 1;
}

bool addon_serial_ok(const addon_slot_t *s, uint32_t gen)
{
    return mine(s) && gen == s_gen;
}

/* open and its device still there: a write or a line change goes out */
static bool usable(const addon_slot_t *s, uint32_t gen)
{
    return addon_serial_ok(s, gen) &&
           !__atomic_load_n(&s_detached, __ATOMIC_ACQUIRE);
}

/* the claim given back (a barrier: no rx after it), the buffer freed */
static void port_drop(void)
{
    addon_slot_t *s = addon_slot(s_owner - 1);

    (void)usb_acm_cli_release(s_name);
    heap_caps_free(s_port);
    addon_mem_account(&s->mem, sizeof(port_t), 0);
    s_port = NULL;
    s_owner = 0;
    s_gen++;
    __atomic_store_n(&s_detached, false, __ATOMIC_RELEASE);
}

static const char *owned(addon_slot_t *s)
{
    char owner[USB_ACM_OWNER_LEN];

    if (!usb_acm_cli_claimed_by(owner, sizeof(owner)))
    {
        return NULL;
    }

    snprintf(s->serial_why, sizeof(s->serial_why), "owned:%s", owner);
    return s->serial_why;
}

const char *addon_serial_open(addon_slot_t *s, int32_t vid, int32_t pid,
                              const addon_line_t *ln, uint32_t *gen)
{
    const addon_perms_t *pm = &s->man.perms;
    usb_acm_device_t dev;
    char name[USB_ACM_OWNER_LEN];
    const char *busy;

    usb_acm_cli_device(&dev);

    if (vid >= 0 && !addon_perm_serial_ok(pm, (uint16_t)vid, (uint16_t)pid))
    {
        return "not_permitted";
    }

    if (!dev.present)
    {
        return "no_device";
    }

    if (!addon_perm_serial_ok(pm, dev.vid, dev.pid))
    {
        return "not_permitted";
    }

    if (vid >= 0 && (dev.vid != vid || dev.pid != pid))
    {
        return "filter";
    }

    if ((busy = owned(s)) != NULL)
    {
        return busy;
    }

    if (!addon_mem_admit(&s->mem, sizeof(port_t)))
    {
        return "no_memory";
    }

    port_t *p = heap_caps_malloc(sizeof(port_t), MALLOC_CAP_SPIRAM);

    if (p == NULL)
    {
        return "no_memory";
    }

    addon_sbuf_reset(&p->sb);
    snprintf(name, sizeof(name), "addon:%s", s->man.id);
    /* before the claim: a detach from its first moment on is kept */
    __atomic_store_n(&s_detached, false, __ATOMIC_RELEASE);

    /* the device judged above, judged again by the claim under its lock:
       one bound meanwhile is refused unless it is any the add-on may open */
    bool any = vid < 0 && pm->serial_any;
    uint16_t want_vid = any ? 0 : (vid >= 0) ? (uint16_t)vid : dev.vid;
    uint16_t want_pid = any ? 0 : (vid >= 0) ? (uint16_t)pid : dev.pid;
    esp_err_t err = usb_acm_cli_claim(name, &OPS, p, ln->idle_ms, want_vid,
                                      want_pid);

    if (err != ESP_OK)
    {
        heap_caps_free(p);
        busy = owned(s);
        return (err == ESP_ERR_NOT_SUPPORTED) ? "console_on"
               : (err == ESP_ERR_NOT_FOUND) ? "filter"
               : (busy != NULL) ? busy
               : (err == ESP_ERR_NO_MEM) ? "no_memory" : "no_device";
    }

    addon_mem_account(&s->mem, 0, sizeof(port_t));
    memcpy(s_name, name, sizeof(s_name));
    s_port = p;
    s_owner = (uint8_t)(addon_slot_index(s) + 1);
    s_gen++;
    s_line = *ln;
    memset(&s_tx, 0, sizeof(s_tx));

    int64_t t0 = esp_timer_get_time();

    err = usb_acm_cli_line(s_name, ln->baud, ln->bits, ln->parity, ln->stop,
                           ln->dtr, ln->rts);
    addon_vm_io(esp_timer_get_time() - t0);

    if (err != ESP_OK)
    {
        port_drop();
        return (err == ESP_ERR_INVALID_ARG) ? "line" : "no_device";
    }

    ESP_LOGI(TAG, "%s: the serial port is open (%04x:%04x, %u baud)",
             s->man.id, dev.vid, dev.pid, (unsigned)ln->baud);
    *gen = s_gen;
    return NULL;
}

const char *addon_serial_write(addon_slot_t *s, uint32_t gen,
                               const uint8_t *data, size_t len,
                               size_t *written)
{
    *written = 0;

    if (!usable(s, gen))
    {
        return "closed";
    }

    if (!addon_txrate_take(&s_tx, addon_now_ms(), len))
    {
        return "rate";
    }

    int64_t t0 = esp_timer_get_time();
    esp_err_t err = usb_acm_cli_write(s_name, data, len, WRITE_WAIT_MS,
                                      written);

    addon_vm_io(esp_timer_get_time() - t0);
    addon_txrate_give(&s_tx, len - *written);

    if (*written == 0 && len > 0)
    {
        return (err == ESP_ERR_TIMEOUT) ? "timeout" : "closed";
    }

    return NULL;
}

bool addon_serial_line(addon_slot_t *s, uint32_t gen, uint32_t baud,
                       bool dtr, bool rts)
{
    if (!usable(s, gen))
    {
        return false;
    }

    int64_t t0 = esp_timer_get_time();
    bool ok = usb_acm_cli_line(s_name, baud, s_line.bits, s_line.parity,
                               s_line.stop, dtr, rts) == ESP_OK;

    addon_vm_io(esp_timer_get_time() - t0);

    if (ok)
    {
        s_line.baud = baud;
    }

    return ok;
}

bool addon_serial_close(addon_slot_t *s, uint32_t gen)
{
    if (!addon_serial_ok(s, gen))
    {
        return false;
    }

    port_drop();
    ESP_LOGI(TAG, "%s: the serial port is given back", s->man.id);
    return true;
}

void addon_serial_stopped(addon_slot_t *s)
{
    if (mine(s))
    {
        port_drop();                    /* nothing called: its VM goes */
        ESP_LOGI(TAG, "%s: its serial port is given back", s->man.id);
    }
}

/* ---- the VM's side ------------------------------------------------------ */

void addon_serial_handler(bvm *vm, const char *key, int arg)
{
    be_getglobal(vm, ADDON_SERIAL_MAP);
    be_pushstring(vm, key);

    if (arg != 0)
    {
        be_pushvalue(vm, arg);
    }
    else
    {
        be_pushnil(vm);
    }

    be_setindex(vm, -3);                /* replaces: be_data_insert never does */
    be_pop(vm, 3);
}

static void put(bvm *vm, const char *key, int kind, int64_t v, const char *t)
{
    be_pushstring(vm, key);

    switch (kind)
    {
        case 0: be_pushint(vm, (bint)v); break;
        case 1: be_pushbool(vm, v != 0); break;
        default:
            if (t != NULL)
            {
                be_pushstring(vm, t);
            }
            else
            {
                be_pushnil(vm);
            }
            break;
    }

    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

void addon_serial_push_info(bvm *vm)
{
    usb_acm_device_t dev;
    char owner[USB_ACM_OWNER_LEN];
    bool held = usb_acm_cli_claimed_by(owner, sizeof(owner));

    usb_acm_cli_device(&dev);
    be_newobject(vm, "map");            /* the instance, then its .p */
    put(vm, "present", 1, dev.present, NULL);
    put(vm, "vid", 0, dev.vid, NULL);
    put(vm, "pid", 0, dev.pid, NULL);
    put(vm, "attaches", 0, dev.attaches, NULL);
    put(vm, "kind", 2, 0, dev.kind);
    put(vm, "owner", 2, 0, held ? owner : NULL);
    be_pop(vm, 1);                      /* the instance is left */
}

/* ---- addon_run: deliveries, a device gone, a device come ------------------- */

void addon_serial_soft(bvm *vm, addon_slot_t *s, int r, const char *key)
{
    if (r == BE_MALLOC_FAIL)
    {
        s->oom = true;
    }

    /* the inner call caught the deadline's (or the memory's) exit: throw
       it on, or the code around this call would run on without a limit */
    if (s->over_time || s->oom)
    {
        be_exit(vm, 0);
    }

    if (r != BE_OK)
    {
        /* texts only: a conversion would run add-on code */
        int top = be_top(vm);

        s->serial_errors++;
        addon_warn(s, "serial %s: %s: %s (it goes on)", key,
                   (top >= 2 && be_isstring(vm, -2)) ? be_tostring(vm, -2)
                                                    : "error",
                   (top >= 1 && be_isstring(vm, -1)) ? be_tostring(vm, -1)
                                                    : "?");
    }
}

/* the handler of @p d. An exception in it is counted and logged and the
   add-on goes on; its time and memory limits stop it as anywhere (the
   flags tell protected_run) */
static void body_deliver(bvm *vm, void *arg)
{
    const delivery_t *d = arg;
    addon_slot_t *s = addon_vm_current();
    const char *key = d->attach ? "attach" : d->reason ? "close" : "data";
    int nargs = 1;

    be_getglobal(vm, ADDON_SERIAL_MAP);
    be_pushstring(vm, key);
    be_getindex(vm, -2);

    if (d->reason != NULL)
    {
        /* gone before the call: a new open() in it keeps its handlers */
        addon_serial_handler(vm, "data", 0);
        addon_serial_handler(vm, "close", 0);
    }

    if (!be_isfunction(vm, -1))
    {
        be_pop(vm, be_top(vm));
        return;
    }

    if (d->attach)
    {
        addon_serial_push_info(vm);
    }
    else if (d->reason != NULL)
    {
        be_pushstring(vm, d->reason);
    }
    else
    {
        be_pushbytes(vm, s_port->chunk, (size_t)d->n);
        be_newobject(vm, "map");
        put(vm, "gap", 1, d->gap, NULL);
        put(vm, "dropped", 0, d->dropped, NULL);
        put(vm, "t_ms", 0, d->t_ms, NULL);
        be_pop(vm, 1);
        nargs = 2;
    }

    addon_serial_soft(vm, s, be_pcall(vm, nargs), key);
    be_pop(vm, be_top(vm));
}

static void deliver(addon_slot_t *s, delivery_t *d)
{
    addon_reason_t r = addon_vm_call(s, body_deliver, d);

    if (r != ADDON_REASON_NONE)
    {
        addon_crash(s, r);
    }
}

static bool attach_news(usb_acm_device_t *dev)
{
    usb_acm_cli_device(dev);
    return dev->present && dev->attaches != s_seen;
}

bool addon_serial_waiting(void)
{
    usb_acm_device_t dev;

    return (s_port != NULL && addon_sbuf_pending(&s_port->sb)) ||
           __atomic_load_n(&s_detached, __ATOMIC_ACQUIRE) || attach_news(&dev);
}

void addon_serial_run(bool (*stop_waits)(void))
{
    usb_acm_device_t dev;
    delivery_t d;

    __atomic_store_n(&s_posted, false, __ATOMIC_RELEASE);

    for (int k = 0; k < DELIVERIES && s_port != NULL && !stop_waits(); k++)
    {
        memset(&d, 0, sizeof(d));
        d.n = addon_sbuf_get(&s_port->sb, s_port->chunk, ADDON_SERIAL_CHUNK,
                             &d.gap, &d.dropped, &d.t_ms);

        if (d.n < 0)
        {
            break;
        }

        deliver(addon_slot(s_owner - 1), &d);
    }

    /* the device went: what it sent first, then on_close("detached") */
    if (s_port != NULL && !addon_sbuf_pending(&s_port->sb) &&
        __atomic_load_n(&s_detached, __ATOMIC_ACQUIRE) && !stop_waits())
    {
        addon_slot_t *s = addon_slot(s_owner - 1);

        port_drop();
        ESP_LOGI(TAG, "%s: the serial device went: its port is closed",
                 s->man.id);
        memset(&d, 0, sizeof(d));
        d.reason = "detached";
        deliver(s, &d);
    }

    /* a device bound is told after the old one's close, so a reopen in
       on_attach finds the port free */
    if (stop_waits() || __atomic_load_n(&s_detached, __ATOMIC_ACQUIRE) ||
        !attach_news(&dev))
    {
        return;
    }

    s_seen = dev.attaches;

    /* a device bound: on_attach of each running add-on it is allowed */
    for (size_t i = 0; i < addon_slot_count() && !stop_waits(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (s->vm != NULL && s->state == ADDON_STATE_RUNNING &&
            addon_perm_serial_ok(&s->man.perms, dev.vid, dev.pid))
        {
            memset(&d, 0, sizeof(d));
            d.attach = true;
            deliver(s, &d);
        }
    }
}
