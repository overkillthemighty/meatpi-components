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
 * @file addon_vm.c
 * @brief Every entry into an add-on's Berry VM: creation, the main file,
 *        a timer's callback, an action's handler, deletion. Each runs on
 *        the addon_run task
 *        inside one protected call, under a deadline (the VM's
 *        observability hook, every 4096 instructions) and with the VM's
 *        heap charged to the add-on (the Berry heap hook).
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "berry.h"
#include "berry_port.h"
/* Berry's own headers: the module cache and the GC's status */
#include "be_byteslib.h"
#include "be_class.h"
#include "be_exec.h"
#include "be_gc.h"
#include "be_mem.h"
#include "be_module.h"
#include "be_string.h"
#include "be_vm.h"

/* be_gc.c's GC_ALLOC and GC_HALT (private there): while GC_ALLOC is set no
   destructor runs; while GC_HALT is set no collection runs */
#define ADDON_GC_ALLOC (1 << 2)
#define ADDON_GC_HALT  (1 << 1)

/* PSRAM an add-on's start leaves free for the firmware, beyond its cap */
#define ADDON_PSRAM_RESERVE (256 * 1024)

/* a call's time spent waiting on I/O (a file read by load(), a write to
   the serial port) is not charged, up to this much a call: past it the
   deadline holds, so a loop of waits cannot keep addon_run */
#define ADDON_IO_CREDIT_US  (500 * 1000)

typedef void (*vm_body_t)(bvm *vm);

static TaskHandle_t s_task EXT_RAM_BSS_ATTR;
static addon_slot_t *volatile s_cur EXT_RAM_BSS_ATTR;
static volatile int64_t s_deadline_us EXT_RAM_BSS_ATTR;
static vm_body_t s_body EXT_RAM_BSS_ATTR;
static const char *s_src EXT_RAM_BSS_ATTR;
static size_t s_src_len EXT_RAM_BSS_ATTR;
static addon_timer_t s_timer EXT_RAM_BSS_ATTR;
static const addon_act_msg_t *s_act EXT_RAM_BSS_ATTR;
static int64_t s_io_us EXT_RAM_BSS_ATTR;          /* this call's credit  */
static addon_vm_fn s_fn EXT_RAM_BSS_ATTR;
static void *s_fn_arg EXT_RAM_BSS_ATTR;

/* ---- the heap hook: charges the add-on whose VM runs ------------------- */

static addon_slot_t *charged(void)
{
    addon_slot_t *s = s_cur;

    if (s == NULL || xTaskGetCurrentTaskHandle() != s_task)
    {
        return NULL; /* script_engine's runs, or the engine between calls */
    }

    return s;
}

static bool hook_admit(size_t more)
{
    addon_slot_t *s = charged();

    return (s == NULL) || addon_mem_admit(&s->mem, more);
}

static void hook_account(size_t freed, size_t taken)
{
    addon_slot_t *s = charged();

    if (s != NULL)
    {
        addon_mem_account(&s->mem, freed, taken);
    }
}

static const berry_port_heap_hook_t HEAP_HOOK = { hook_admit, hook_account };

void addon_vm_install_hooks(void *task)
{
    s_task = (TaskHandle_t)task;
    berry_port_set_heap_hook(&HEAP_HOOK);
}

addon_slot_t *addon_vm_current(void)
{
    return s_cur;
}

void addon_vm_io(int64_t us)
{
    int64_t room = ADDON_IO_CREDIT_US - s_io_us;

    if (s_cur == NULL || us <= 0 || room <= 0)
    {
        return;
    }

    us = (us < room) ? us : room;
    s_io_us += us;

    if (s_deadline_us != 0)
    {
        s_deadline_us += us;
    }
}

/* ---- the observability hook: the deadline and the memory error -------- */

static void obs_hook(bvm *vm, int event, ...)
{
    addon_slot_t *s = s_cur;

    if (s == NULL)
    {
        return;
    }

    if (event == BE_OBS_MALLOC_FAIL)
    {
        s->oom = true;
        return;
    }

    if (event == BE_OBS_VM_HEARTBEAT && s_deadline_us != 0 &&
        esp_timer_get_time() > s_deadline_us)
    {
        /* be_exit, not be_raise: Berry's except catches BE_EXCEPTION only,
           so a loop that catches every error still ends here (a raised
           error landed inside such a loop's try and kept it going) */
        s->over_time = true;
        be_exit(vm, 0);
    }
}

/* ---- one protected call ------------------------------------------------ */

static int body_native(bvm *vm)
{
    s_body(vm);
    be_return_nil(vm);
}

static addon_reason_t verdict(addon_slot_t *s, int r, uint32_t refused,
                              uint32_t limit_ms)
{
    bvm *vm = s->vm;

    if (s->oom || r == BE_MALLOC_FAIL)
    {
        if (s->mem.refused != refused)
        {
            snprintf(s->detail, sizeof(s->detail), "it needed more than "
                     "its %u KB of PSRAM", (unsigned)s->man.psram_kb);
        }
        else
        {
            snprintf(s->detail, sizeof(s->detail), "the PSRAM is full");
        }

        return ADDON_REASON_OOM;
    }

    if (s->over_time)
    {
        snprintf(s->detail, sizeof(s->detail), "it ran longer than %u ms "
                 "without returning", (unsigned)limit_ms);
        return ADDON_REASON_TIMEOUT;
    }

    if (r != BE_OK)
    {
        /* outside the protected call: texts only, never a conversion (an
           instance's tostring() would run add-on code unprotected) */
        int top = be_top(vm);
        const char *kind = (top >= 2 && be_isstring(vm, -2))
                           ? be_tostring(vm, -2) : NULL;
        const char *msg = (top >= 1 && be_isstring(vm, -1))
                          ? be_tostring(vm, -1) : NULL;

        snprintf(s->detail, sizeof(s->detail), "%s: %s",
                 kind ? kind : "error", msg ? msg : "?");
        return ADDON_REASON_EXCEPTION;
    }

    return ADDON_REASON_NONE;
}

/** Run @p body in a protected call within @p limit_ms. With @p charge the
 *  time counts against the add-on's CPU share. */
static addon_reason_t protected_run(addon_slot_t *s, vm_body_t body,
                                    uint32_t limit_ms, bool charge)
{
    bvm *vm = s->vm;
    uint32_t refused = s->mem.refused;

    s->over_time = false;
    s->oom = false;
    s_body = body;
    s_io_us = 0;

    int64_t t0 = esp_timer_get_time();

    s_deadline_us = t0 + (int64_t)limit_ms * 1000;
    be_pushntvfunction(vm, body_native);

    int r = be_pcall(vm, 0);
    int64_t t1 = esp_timer_get_time();

    s_deadline_us = 0;

    addon_reason_t why = verdict(s, r, refused, limit_ms);

    be_pop(vm, be_top(vm));

    if (why == ADDON_REASON_NONE && charge)
    {
        addon_cpu_limits_t lim = addon_cpu_limits(s->man.cpu);

        int64_t busy = t1 - t0 - s_io_us;   /* waits on I/O not charged */

        if (addon_cpu_charge(&s->cpu, t1 / 1000,
                             (uint32_t)((busy > 0) ? busy : 0),
                             lim.duty_permille))
        {
            snprintf(s->detail, sizeof(s->detail), "it used more than %u %% "
                     "of the CPU in 10 s", (unsigned)(lim.duty_permille / 10));
            why = ADDON_REASON_CPU;
        }
    }

    return why;
}

/* ---- the main file ------------------------------------------------------ */

/* Modules an add-on does not get: introspect (with bytes() it reads and
 * writes any address), global (the engine's own globals), debug and
 * solidify (they write through the console port script_engine captures).
 * Each is cached as nil, so `import` hands back nil. */
static void block_modules(bvm *vm)
{
    static const char *const BLOCKED[] =
    {
        "introspect", "global", "debug", "solidify",
    };

    for (size_t i = 0; i < sizeof(BLOCKED) / sizeof(BLOCKED[0]); i++)
    {
        be_pushnil(vm);
        be_cache_module(vm, be_newstr(vm, BLOCKED[i]));
        be_pop(vm, 1);
    }
}

static void body_setup(bvm *vm)
{
    addon_slot_t *s = s_cur;

    block_modules(vm);
    /* default deny: the always-allowed bindings, then only what the
       manifest's permissions grant */
    addon_bind_register(vm);
    addon_bind_hooks_register(vm);
    addon_bind_lib_register(vm);
    addon_bind_perm_register(vm, &s->man.perms);

    int64_t t0 = esp_timer_get_time();
    int r = be_loadbuffer(vm, s->man.main, s_src, s_src_len);

    s->compile_ms = (uint32_t)((esp_timer_get_time() - t0) / 1000);

    if (r != BE_OK)
    {
        if (r == BE_MALLOC_FAIL)
        {
            s->oom = true;
        }

        be_raise(vm, (be_top(vm) >= 2) ? be_tostring(vm, -2) : "syntax_error",
                 (be_top(vm) >= 1) ? be_tostring(vm, -1) : "?");
    }

    be_call(vm, 0);
    be_pop(vm, 1);
}

addon_reason_t addon_vm_start(addon_slot_t *s, const char *src, size_t len)
{
    size_t cap = (size_t)s->man.psram_kb * 1024;

    if (heap_caps_get_free_size(MALLOC_CAP_SPIRAM) < cap + ADDON_PSRAM_RESERVE)
    {
        snprintf(s->detail, sizeof(s->detail), "there is not enough PSRAM "
                 "free to start it");
        return ADDON_REASON_OOM;
    }

    memset(&s->mem, 0, sizeof(s->mem));
    memset(&s->cpu, 0, sizeof(s->cpu));
    s->mem.cap = cap;
    s_cur = s;

    /* outside a protected call a refused block would abort the device:
       the VM itself is charged but never refused */
    s->vm = be_vm_new();
    s->vm->sandboxed = btrue;           /* untrusted code: see be_vm.h */
    s->mem.enforce = true;

    if (s->mem.used > cap)
    {
        snprintf(s->detail, sizeof(s->detail), "an empty VM takes more "
                 "than its %u KB of PSRAM", (unsigned)s->man.psram_kb);
        s_cur = NULL;
        return ADDON_REASON_OOM;
    }

    be_set_obs_hook(s->vm, obs_hook);
    s_src = src;
    s_src_len = len;

    addon_reason_t why = protected_run(s, body_setup, ADDON_START_LIMIT_MS,
                                       false);

    s_src = NULL;
    s_cur = NULL;
    return why;
}

/* ---- a timer's callback ------------------------------------------------ */

static void body_timer(bvm *vm)
{
    be_getglobal(vm, ADDON_CB_MAP);
    be_pushint(vm, (bint)s_timer.id);
    be_getindex(vm, -2);

    if (!be_isfunction(vm, -1))
    {
        be_pop(vm, 3); /* cancelled meanwhile */
        return;
    }

    if (s_timer.period_ms == 0)
    {
        addon_bind_forget_timer(vm, s_timer.id); /* once: forgotten first */
    }

    be_call(vm, 0);
    be_pop(vm, 3);
}

addon_reason_t addon_vm_timer(addon_slot_t *s, const addon_timer_t *t)
{
    if (s->vm == NULL)
    {
        return ADDON_REASON_NONE;
    }

    s_cur = s;
    s_timer = *t;

    addon_reason_t why = protected_run(s, body_timer,
                                       addon_cpu_limits(s->man.cpu).cb_limit_ms,
                                       true);

    s_cur = NULL;
    return why;
}

/* ---- an action's handler ---------------------------------------------- */

static void body_action(bvm *vm)
{
    addon_slot_t *s = s_cur;

    be_getglobal(vm, ADDON_ACT_MAP);
    be_pushstring(vm, s->man.hooks.action[s_act->action].name);
    be_getindex(vm, -2);

    if (!be_isfunction(vm, -1))
    {
        be_pop(vm, 3); /* none set in this run: on_action() set the bit */
        return;
    }

    addon_bind_push_args(vm, s_act);
    be_call(vm, 1);
    be_pop(vm, 4);
}

addon_reason_t addon_vm_action(addon_slot_t *s, const addon_act_msg_t *m)
{
    if (s->vm == NULL)
    {
        return ADDON_REASON_NONE;
    }

    s_cur = s;
    s_act = m;

    addon_reason_t why = protected_run(s, body_action,
                                       addon_cpu_limits(s->man.cpu).cb_limit_ms,
                                       true);

    s_act = NULL;
    s_cur = NULL;
    return why;
}

/* ---- any other call (the serial port's) --------------------------------- */

static void body_fn(bvm *vm)
{
    s_fn(vm, s_fn_arg);
}

addon_reason_t addon_vm_call(addon_slot_t *s, addon_vm_fn fn, void *arg)
{
    if (s->vm == NULL)
    {
        return ADDON_REASON_NONE;
    }

    s_cur = s;
    s_fn = fn;
    s_fn_arg = arg;

    addon_reason_t why = protected_run(s, body_fn,
                                       addon_cpu_limits(s->man.cpu).cb_limit_ms,
                                       true);

    s_fn = NULL;
    s_cur = NULL;
    return why;
}

/* ---- the end ------------------------------------------------------------ */

/* The buffers of the bytes objects still alive. bytes frees its buffer in
   its deinit, and no deinit runs at the deletion (below), so each stop
   would leak them. Freed here in C, as bytes' own deinit does, without
   running any of the add-on's code: an instance whose class is the
   builtin bytes (a subclass's bytes part is an instance of its own in the
   GC list). A mapped buffer is not the VM's, and a solidified one is in
   flash: both are left alone. Nothing here can raise. */
static void free_bytes_buffers(bvm *vm)
{
    /* no collection and no destructor from here on, even if a name below
       ever had to be allocated (they are constant strings today) */
    vm->gc.status |= ADDON_GC_HALT | ADDON_GC_ALLOC;
    be_stack_require(vm, 5);
    be_getbuiltin(vm, "bytes");
    bvalue *cv = be_indexof(vm, -1);
    const void *cls = var_isclass(cv) ? var_toobj(cv) : NULL;
    be_pop(vm, 1);

    if (cls == NULL)
    {
        return;
    }

    for (bgcobject *o = vm->gc.list; o != NULL; o = o->next)
    {
        if (o->type != BE_INSTANCE || (const void *)((binstance *)o)->_class != cls)
        {
            continue;
        }

        var_setinstance(vm->top, (binstance *)o);
        be_incrtop(vm);
        be_getmember(vm, -1, ".p");
        void *buf = be_tocomptr(vm, -1);
        be_getmember(vm, -2, ".len");
        int32_t len = be_toint(vm, -1);
        be_getmember(vm, -3, ".size");
        int32_t size = be_toint(vm, -1);
        be_pop(vm, 3);

        bool mapped = (size == BYTES_SIZE_MAPPED || size == BYTES_SIZE_SOLIDIFIED);

        if (buf != NULL && !mapped)
        {
            be_realloc(vm, buf, (size_t)((size < 0) ? len : size), 0);
            be_pushcomptr(vm, NULL);
            be_setmember(vm, -2, ".p");
            be_pop(vm, 1);
        }

        be_pop(vm, 1);
    }
}

size_t addon_vm_stop(addon_slot_t *s)
{
    if (s->vm != NULL)
    {
        s_cur = s;
        s->mem.enforce = false;
        free_bytes_buffers(s->vm);
        /* No deinit() runs at the deletion: it would run outside any
           protected call and without a deadline (an error in it aborts
           the device, a loop in it hangs the task). Berry skips the
           destructors while its GC says it is allocating. */
        s->vm->gc.status |= ADDON_GC_ALLOC;
        be_vm_delete(s->vm);
        s->vm = NULL;
        s_cur = NULL;
    }

    (void)addon_timers_cancel_slot(addon_timers(), addon_slot_index(s));

    size_t left = s->mem.used;

    s->mem.used = 0;
    return left;
}
