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
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "berry.h"
#include "berry_port.h"
/* Berry's own headers: the module cache and the GC's status */
#include "be_class.h"
#include "be_exec.h"
#include "be_gc.h"
#include "be_mem.h"
#include "be_module.h"
#include "be_string.h"
#include "be_vm.h"

/* be_gc.c's GC_ALLOC (private there): while it is set no destructor runs */
#define ADDON_GC_ALLOC (1 << 2)

/* PSRAM an add-on's start leaves free for the firmware, beyond its cap */
#define ADDON_PSRAM_RESERVE (256 * 1024)

/* a call's time spent waiting on I/O (a file read by load(), a write to
   the serial port) is not charged, up to this much a call: past it the
   deadline holds, so a loop of waits cannot keep addon_run */
#define ADDON_IO_CREDIT_US  (500 * 1000)

/* a stop waits for the running call: a callback gets no grace while a
   stop waits (past_deadline), and without a stop it ends within its
   limit, the I/O credit and the grace: within that wait too */
_Static_assert((int64_t)ADDON_CALL_LIMIT_MAX_MS * 1000 + ADDON_IO_CREDIT_US +
               ADDON_PREEMPT_GRACE_US < (int64_t)ADDON_STOP_WAIT_MS * 1000,
               "a callback's longest call outlasts a stop's wait");
_Static_assert((int64_t)ADDON_START_LIMIT_MS * 1000 + ADDON_IO_CREDIT_US <
               (int64_t)ADDON_STOP_WAIT_MS * 1000,
               "a main file's longest run outlasts a stop's wait");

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
static int64_t s_waits_us EXT_RAM_BSS_ATTR;       /* all its I/O waits   */
static int64_t s_comp_us EXT_RAM_BSS_ATTR;        /* credited computing  */
static bool s_starved EXT_RAM_BSS_ATTR;           /* stopped at the grace */
static int64_t s_stop_used_us EXT_RAM_BSS_ATTR;   /* its own time then   */
static int64_t s_stop_wall_us EXT_RAM_BSS_ATTR;   /* its wall time then  */
static int64_t s_t0_us EXT_RAM_BSS_ATTR;          /* this call's start   */
static int64_t s_run0_us EXT_RAM_BSS_ATTR;        /* own run time then   */
static int64_t s_limit_us EXT_RAM_BSS_ATTR;       /* this call's limit   */
static int64_t s_grace_us EXT_RAM_BSS_ATTR;       /* for other tasks     */
static addon_vm_fn s_fn EXT_RAM_BSS_ATTR;
static void *s_fn_arg EXT_RAM_BSS_ATTR;

static int64_t own_run_us(void);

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

    if (own_run_us() < 0)
    {
        ESP_LOGW("addon_manager", "no FreeRTOS run time stats: add-ons are "
                 "charged wall time, other tasks' time included");
    }
}

addon_slot_t *addon_vm_current(void)
{
    return s_cur;
}

void addon_vm_io(int64_t us)
{
    int64_t room = ADDON_IO_CREDIT_US - s_io_us;

    if (s_cur != NULL && us > 0)
    {
        s_waits_us += us;   /* charged past the credit (addon_cpu_busy) */
    }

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

/* 2026-12-31: a long computation in C (a crypto key exchange, 100s of ms) is
   credited like an I/O wait, from the same credit: the call's limit is not
   charged with it, and the stop's wait still holds. Its own run time is taken
   out of the call's used time, but the 10 s CPU budget is charged in full
   (addon_vm_call), so a loop of them is still stopped there. */
void addon_vm_compute(int64_t us)
{
    int64_t room = ADDON_IO_CREDIT_US - s_io_us;

    if (s_cur == NULL || us <= 0 || room <= 0)
    {
        return;
    }

    us = (us < room) ? us : room;
    s_io_us += us;
    s_waits_us += us;   /* as a wait: else the waits past the credit lose it */
    s_comp_us += us;

    if (s_deadline_us != 0)
    {
        s_deadline_us += us;
    }
}

/* ---- the call's own CPU time --------------------------------------------- */

/** The addon_run task's run time so far in us, or -1 without FreeRTOS run
 *  time stats on esp_timer. The scheduler adds a task's time at a context
 *  switch, so a yield first brings it up to now. */
static int64_t own_run_us(void)
{
#if CONFIG_FREERTOS_GENERATE_RUN_TIME_STATS && \
    CONFIG_FREERTOS_RUN_TIME_STATS_USING_ESP_TIMER && \
    CONFIG_FREERTOS_USE_TRACE_FACILITY
    TaskStatus_t st;

    taskYIELD();
    vTaskGetInfo(NULL, &st, pdFALSE, eRunning);
    return (int64_t)st.ulRunTimeCounter;
#else
    return -1;
#endif
}

/** The CPU time this call has used up to @p now_us, and @p run_us of own
 *  run time then (-1: not known). */
static int64_t call_used_us(int64_t now_us, int64_t run_us)
{
    int64_t run = (run_us >= 0 && s_run0_us >= 0) ? run_us - s_run0_us : -1;

    if (run >= 0)
    {
        run = (run > s_comp_us) ? run - s_comp_us : 0;   /* credited computing */
    }

    return addon_cpu_busy(now_us - s_t0_us, s_io_us, s_waits_us, run);
}

/* ---- the observability hook: the deadline and the memory error -------- */

/** Past the deadline at @p t, or past the limit and its I/O waits while a
 *  stop, remove or disable waits: a grace given before ends then. */
static bool past_deadline(int64_t t)
{
    return s_deadline_us != 0 &&
           (t > s_deadline_us ||
            (addon_mgr_stop_wanted() && t - s_t0_us > s_limit_us + s_io_us));
}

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

    if (event == BE_OBS_VM_HEARTBEAT && past_deadline(esp_timer_get_time()))
    {
        /* the wall time is up: time other tasks took does not count */
        int64_t run = own_run_us();
        int64_t now = esp_timer_get_time();
        int64_t used = call_used_us(now, run);
        /* no grace while a stop, remove or disable waits for addon_run:
           the deadline is only looked at here, so a call ends some time
           after it, and that wait is ADDON_STOP_WAIT_MS */
        int64_t more = addon_deadline_more(s_limit_us, now - s_t0_us, s_io_us,
                                           used, addon_mgr_stop_wanted()
                                                 ? 0 : s_grace_us);

        if (more > 0)
        {
            s_deadline_us = now + more;
            return;
        }

        s_starved = (used < s_limit_us);
        s_stop_used_us = used;
        s_stop_wall_us = now - s_t0_us;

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

    if (s->over_time && s_starved)
    {
        /* the detail has no room for the times: a line of their own */
        ESP_LOGW("addon_manager", "%s: %u ms of its own time in %u ms",
                 s->man.id, (unsigned)(s_stop_used_us / 1000),
                 (unsigned)(s_stop_wall_us / 1000));
        snprintf(s->detail, sizeof(s->detail), "it could not finish within "
                 "%u ms: other work had the processor", (unsigned)limit_ms);
        return ADDON_REASON_TIMEOUT;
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
    s_waits_us = 0;
    s_comp_us = 0;
    s_starved = false;
    addon_bind_log_reset();             /* 2026-12-30: log() nesting */

    s_run0_us = own_run_us();

    int64_t t0 = esp_timer_get_time();

    s_t0_us = t0;
    s_limit_us = (int64_t)limit_ms * 1000;
    s_grace_us = (charge) ? ADDON_PREEMPT_GRACE_US : 0;  /* main file: none */
    s_deadline_us = t0 + s_limit_us;
    be_pushntvfunction(vm, body_native);

    int r = be_pcall(vm, 0);
    int64_t t1 = esp_timer_get_time();

    s_deadline_us = 0;

    /* the 10 s budget is charged with credited computing too */
    int64_t busy = (charge) ? call_used_us(t1, own_run_us()) + s_comp_us : 0;

    addon_reason_t why = verdict(s, r, refused, limit_ms);

    be_pop(vm, be_top(vm));

    if (why == ADDON_REASON_NONE && charge)
    {
        addon_cpu_limits_t lim = addon_cpu_limits(s->man.cpu);

        /* waits on I/O and time other tasks took are not charged */
        if (addon_cpu_charge(&s->cpu, t1 / 1000, (uint32_t)busy,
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
        /* 2026-12-30: its code did not run: not an OOM crash */
        return ADDON_REASON_NO_PSRAM;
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

size_t addon_vm_stop(addon_slot_t *s)
{
    if (s->vm != NULL)
    {
        s_cur = s;
        s->mem.enforce = false;
        /* No deinit() runs at the deletion: it would run outside any
           protected call and without a deadline (an error in it aborts
           the device, a loop in it hangs the task). Berry skips the
           destructors while its GC says it is allocating, and then frees
           the buffer of each bytes in C (be_bytes_free_dead), so a stop
           leaks none of them. */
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
