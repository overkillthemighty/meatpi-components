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
 * @file addon_manager_private.h
 * @brief The engine's internals. The pure parts (addon_manifest.c,
 *        addon_core.c, addon_timer.c) are host-tested; the glue
 *        (addon_manager.c, addon_vm.c, addon_bind.c, addon_http.c) runs
 *        on the device.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "addon_manager.h"

/* ---- limits ---------------------------------------------------------- */

#define ADDON_ROOT              "/data/addons"
#define ADDON_MANIFEST_MAX      4096        /* manifest.json, bytes        */
#define ADDON_SRC_MAX           (96 * 1024) /* the main file, bytes        */
#define ADDON_PSRAM_KB_MIN      16
#define ADDON_PSRAM_KB_MAX      1024
#define ADDON_PSRAM_KB_DEFAULT  64
#define ADDON_TIMERS_MAX        128         /* all add-ons: 16 each        */
#define ADDON_TIMERS_PER_ADDON  16
#define ADDON_EVERY_MIN_MS      100
#define ADDON_CPU_WINDOW_MS     10000
#define ADDON_START_LIMIT_MS    2000        /* the main file's own run     */
#define ADDON_CRASH_LIMIT       3
#define ADDON_CRASH_WINDOW_MS   (10 * 60 * 1000)
#define ADDON_RESTART_DELAY_MS  10000
#define ADDON_KEYS_MAX          128         /* event keys, all add-ons     */
#define ADDON_KEYS_PER_ADDON    16          /* new keys one add-on brings  */
#define ADDON_EMIT_PER_S        10          /* events an add-on emits      */
#define ADDON_EMIT_BURST        20
#define ADDON_KEY_LEN           16          /* 15 characters + NUL         */
#define ADDON_NAME_LEN          32
#define ADDON_MAIN_LEN          32
#define ADDON_FW_LEN            24

/* ---- the manifest (addon_manifest.c, pure) ---------------------------- */

typedef struct
{
    char              id[ADDON_ID_LEN];
    char              version[ADDON_VERSION_LEN];
    char              name[ADDON_NAME_LEN];       /* "" when not given   */
    char              main[ADDON_MAIN_LEN];       /* "main.be" default   */
    char              firmware[ADDON_FW_LEN];     /* "" when not given   */
    uint32_t          psram_kb;
    addon_cpu_class_t cpu;
    uint8_t           n_permissions;
} addon_manifest_t;

/**
 * Parse manifest.json (@p len bytes, not NUL-terminated). Unknown keys are
 * skipped. On a refusal @p err holds one plain sentence.
 * @return ESP_OK, ESP_ERR_INVALID_ARG (refused), ESP_ERR_INVALID_SIZE (too
 *         long or nested too deep).
 */
esp_err_t addon_manifest_parse(const char *json, size_t len,
                               addon_manifest_t *out, char *err,
                               size_t err_len);

/** An add-on id: 1 to 15 of a-z, 0-9 and _. */
bool addon_id_ok(const char *id);

/** A file of the add-on's folder: 1 to 31 of A-Z a-z 0-9 _ - . ending in
 *  ".be", no "..". */
bool addon_file_name_ok(const char *name);

/* ---- PSRAM meter, CPU window, crash limit, key pool (addon_core.c) ---- */

typedef struct
{
    size_t   used;
    size_t   peak;
    size_t   cap;
    uint32_t refused;   /* allocations refused at the cap              */
    bool     enforce;   /* off while the VM itself is created          */
} addon_mem_t;

/** May @p more bytes be taken? Counts a refusal. */
bool addon_mem_admit(addon_mem_t *m, size_t more);

/** @p freed bytes given back, @p taken taken (the heap's block sizes). */
void addon_mem_account(addon_mem_t *m, size_t freed, size_t taken);

typedef struct
{
    uint32_t cb_limit_ms;       /* one callback                           */
    uint16_t duty_permille;     /* busy share of a 10 s window            */
} addon_cpu_limits_t;

addon_cpu_limits_t addon_cpu_limits(addon_cpu_class_t cls);

typedef struct
{
    int64_t  window_ms;         /* start of the current window, 0 = none  */
    uint64_t busy_us;           /* busy in the current window             */
    uint16_t last_permille;     /* the last full window's duty            */
    bool     had_window;
} addon_cpu_t;

/**
 * Charge @p busy_us of callback time that ended at @p now_ms. A window
 * that ended is closed first (its duty kept for the report).
 * @return true when the current window's busy time passed @p limit_permille
 *         of the window: the add-on is over its CPU budget.
 */
bool addon_cpu_charge(addon_cpu_t *c, int64_t now_ms, uint32_t busy_us,
                      uint16_t limit_permille);

/** The duty to report, in permille: the last full window's, or the
 *  current one's share so far before the first window closed. */
uint16_t addon_cpu_duty(const addon_cpu_t *c, int64_t now_ms);

typedef struct
{
    int64_t  at_ms[ADDON_CRASH_LIMIT];
    uint8_t  n;                 /* entries in at_ms (newest last)         */
    uint16_t total;             /* since boot                             */
} addon_crashes_t;

/** Record a crash at @p now_ms. @return true when it is the
 *  ADDON_CRASH_LIMIT-th within ADDON_CRASH_WINDOW_MS: disable the add-on. */
bool addon_crash_record(addon_crashes_t *c, int64_t now_ms);

typedef struct
{
    char    key[ADDON_KEYS_MAX][ADDON_KEY_LEN];
    uint8_t owner[ADDON_KEYS_MAX];   /* the add-on that brought it       */
    size_t  n;
} addon_keys_t;

/**
 * The pool's copy of event key @p key (1 to 15 of a-z, 0-9 and _), added
 * when new. Event keys must outlive the event (event_manager keeps the
 * pointer), so they are never removed. A key already there is shared;
 * add-on @p owner brings ADDON_KEYS_PER_ADDON new ones at most, so one
 * add-on cannot fill the pool for the others. NULL: a bad key, or no room.
 */
const char *addon_key_intern(addon_keys_t *pool, const char *key,
                             uint8_t owner);

typedef struct
{
    int64_t  last_ms;            /* 0: never used                          */
    uint32_t milli_tokens;       /* tokens x 1000                          */
} addon_rate_t;

/** One event of an add-on at @p now_ms: ADDON_EMIT_PER_S a second, bursts
 *  of ADDON_EMIT_BURST. false: over its rate, the event is not sent. */
bool addon_rate_take(addon_rate_t *r, int64_t now_ms);

/** An event name an add-on emits: 1 to 15 of a-z, 0-9, _ and '.'. */
bool addon_event_name_ok(const char *name);

const char *addon_state_name(addon_state_t st);
const char *addon_reason_name(addon_reason_t why);
const char *addon_cpu_class_name(addon_cpu_class_t cls);

/* ---- the timer wheel (addon_timer.c, pure) ---------------------------- */

typedef struct
{
    uint32_t id;
    uint8_t  slot;              /* the add-on                             */
    int64_t  due_ms;
    uint32_t period_ms;         /* 0: once                                */
} addon_timer_t;

typedef struct
{
    addon_timer_t t[ADDON_TIMERS_MAX];  /* sorted by due_ms, ties in order */
    size_t   n;
    uint32_t last_id;
} addon_timers_t;

void addon_timers_init(addon_timers_t *w);

/** A timer of add-on @p slot. @return its id (never 0), or 0 when the
 *  wheel or the add-on's share of it is full. */
uint32_t addon_timers_add(addon_timers_t *w, uint8_t slot, int64_t due_ms,
                          uint32_t period_ms);

/** Cancel timer @p id if it is add-on @p slot's. */
bool addon_timers_cancel(addon_timers_t *w, uint8_t slot, uint32_t id);

/** Cancel every timer of add-on @p slot. @return how many. */
size_t addon_timers_cancel_slot(addon_timers_t *w, uint8_t slot);

size_t addon_timers_count_slot(const addon_timers_t *w, uint8_t slot);

/** The earliest due time. false when the wheel is empty. */
bool addon_timers_next(const addon_timers_t *w, int64_t *due_ms);

/**
 * Take the earliest timer due at @p now_ms into @p out. A periodic one is
 * put back for its next period (one period after now when it fell more
 * than a period behind: no burst of catch-up calls). false: none due.
 */
bool addon_timers_pop_due(addon_timers_t *w, int64_t now_ms,
                          addon_timer_t *out);

/* ---- the slots and the glue ------------------------------------------- */

struct bvm;

typedef struct
{
    char              dir[ADDON_ID_LEN];   /* the folder's name           */
    addon_manifest_t  man;
    addon_state_t     state;
    addon_reason_t    reason;
    char              detail[ADDON_DETAIL_LEN];
    addon_mem_t       mem;
    addon_cpu_t       cpu;
    addon_crashes_t   crashes;
    int64_t           started_ms;
    int64_t           restart_ms;          /* 0: none planned             */
    uint32_t          compile_ms;          /* its main file, last start   */
    addon_rate_t      emit_rate;
    uint32_t          emit_dropped;        /* over its rate               */
    struct bvm       *vm;
    bool              over_time;           /* set by the VM hook          */
    bool              oom;                 /* set by the VM hook          */
} addon_slot_t;

/* addon_manager.c */
addon_slot_t *addon_slot(uint8_t i);
uint8_t addon_slot_index(const addon_slot_t *s);
int64_t addon_now_ms(void);
void addon_lock(void);
void addon_unlock(void);
addon_timers_t *addon_timers(void);
addon_keys_t *addon_keys(void);

/* addon_vm.c: every entry into a VM goes through here, on the add-on
 * task. Each returns ADDON_REASON_NONE, or why the add-on must stop with a
 * sentence in s->detail; the caller then calls addon_vm_stop(). */
void addon_vm_install_hooks(void *task);
addon_reason_t addon_vm_start(addon_slot_t *s, const char *src, size_t len);
addon_reason_t addon_vm_timer(addon_slot_t *s, const addon_timer_t *t);

/** Delete the VM and its timers. @return the bytes it left behind (a
 *  leak: the meter is set back to 0). */
size_t addon_vm_stop(addon_slot_t *s);

/** The add-on whose VM runs now (NULL outside a call). */
addon_slot_t *addon_vm_current(void);

/* addon_bind.c: the add-on's bindings, inside a protected call */
void addon_bind_register(struct bvm *vm);
void addon_bind_forget_timer(struct bvm *vm, uint32_t id);
extern const char ADDON_CB_MAP[];

/* addon_http.c */
esp_err_t addon_http_register(void);
