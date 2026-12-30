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
 * @brief The engine's internals. The pure parts (addon_json.c,
 *        addon_manifest.c, addon_manifest_hooks.c,
 *        addon_manifest_settings.c, addon_core.c, addon_timer.c,
 *        addon_hooks.c) are host-tested; the glue
 *        (addon_manager.c, addon_vm.c, addon_bind.c, addon_bind_hooks.c,
 *        addon_reg.c, addon_tramp.c, addon_settings.c, addon_http.c,
 *        addon_serial.c) runs on the device.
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
#define ADDON_SD_KB_MIN         1           /* resources.sd_kb (2026-12-18) */
#define ADDON_SD_KB_MAX         65536
#define ADDON_SD_KB_DEFAULT     1024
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

#include "addon_hooks.h"
#include "addon_logsd.h"

/* ---- the manifest (addon_manifest.c, pure) ---------------------------- */

typedef struct
{
    char              id[ADDON_ID_LEN];
    char              version[ADDON_VERSION_LEN];
    char              name[ADDON_NAME_LEN];       /* "" when not given   */
    char              main[ADDON_MAIN_LEN];       /* "main.be" default   */
    char              firmware[ADDON_FW_LEN];     /* "" when not given   */
    uint32_t          psram_kb;
    uint32_t          sd_kb;                  /* `sd` quota, KB      */
    addon_cpu_class_t cpu;
    uint8_t           n_permissions;          /* names in the list   */
    addon_perms_t     perms;                  /* what they grant     */
    addon_ble_decl_t  ble;                    /* what it needs of Bluetooth */
    addon_hooks_t     hooks;                      /* all optional        */
} addon_manifest_t;

/* ---- the JSON scanner (addon_json.c, pure): allocates nothing --------- */

typedef struct
{
    const char *p;
    const char *end;
    char       *err;
    size_t      err_len;
    bool        too_deep;
} addon_js_t;

void addon_js_ws(addon_js_t *j);
bool addon_js_eat(addon_js_t *j, char c);

/** A string into @p out (NULL: skipped); @p fit is false when it did not
 *  fit in @p cap. Escapes are decoded; a \u outside ASCII becomes '?'. */
bool addon_js_string(addon_js_t *j, char *out, size_t cap, bool *fit);
bool addon_js_number(addon_js_t *j, double *out);
bool addon_js_literal(addon_js_t *j, const char *word);

/** Skip one value of any kind, @p depth levels down. */
bool addon_js_skip(addon_js_t *j, int depth);

/** @p sentence into the caller's err: ESP_ERR_INVALID_ARG. */
esp_err_t addon_js_refuse(addon_js_t *j, const char *sentence);

/** Not valid JSON, or nested too deep (ESP_ERR_INVALID_SIZE). */
esp_err_t addon_js_malformed(addon_js_t *j);

/** A string field; refuses one that is not a text or does not fit. */
esp_err_t addon_js_field_string(addon_js_t *j, char *out, size_t cap,
                                const char *too_long);

/* ---- the manifest's hook keys (addon_manifest_hooks.c, _settings.c, pure) */

#define ADDON_JS_ITEM_DEPTH 3   /* the manifest, a list, an item: its values */

/** A sentence made from @p fmt into the caller's err: ESP_ERR_INVALID_ARG. */
esp_err_t addon_js_refusef(addon_js_t *j, const char *fmt, ...);

typedef esp_err_t (*addon_js_member_fn)(addon_js_t *j, const char *key,
                                        void *ctx);

/** An object's members, one @p member call each; a key longer than 15
 *  characters is skipped with its value. Not an object: @p shape. */
esp_err_t addon_js_object(addon_js_t *j, const char *shape,
                          addon_js_member_fn member, void *ctx);

/** @p name among the first @p n names, @p stride bytes apart. */
bool addon_hook_seen(const char *first, size_t stride, uint8_t n,
                     const char *name);

/** A hook's name field: refused with @p sentence unless it is 1 to 15 of
 *  a-z, 0-9 and _. */
esp_err_t addon_hook_name_field(addon_js_t *j, char *out,
                                const char *sentence);

/** Item @p i of `settings` into h->setting[i] (addon_manifest_settings.c). */
esp_err_t addon_manifest_setting_item(addon_js_t *j, addon_hooks_t *h,
                                      uint8_t i);

/** @p key is one of statuses, events, actions, values, settings: its
 *  value is read into m->hooks (*handled true). Otherwise nothing is read
 *  and *handled is false. */
esp_err_t addon_manifest_hook_key(addon_js_t *j, const char *key,
                                  addon_manifest_t *m, bool *handled);

/** What can be judged only with the whole manifest read: each status id
 *  is the add-on's id, or its id, '_' and more. */
esp_err_t addon_manifest_hooks_check(addon_js_t *j,
                                     const addon_manifest_t *m);

/** A hook's own name (action, value, event, setting key): 1 to 15 of
 *  a-z, 0-9 and _. */
bool addon_hook_name_ok(const char *name);

/** Status @p sid of add-on @p id: @p id itself, or @p id + "_" + more,
 *  15 characters at most. */
bool addon_status_id_ok(const char *id, const char *sid);

/**
 * Parse manifest.json (@p len bytes, not NUL-terminated). Unknown keys are
 * skipped. On a refusal @p err holds one plain sentence.
 * @return ESP_OK, ESP_ERR_INVALID_ARG (refused), ESP_ERR_INVALID_SIZE (too
 *         long or nested too deep).
 */
esp_err_t addon_manifest_parse(const char *json, size_t len,
                               addon_manifest_t *out, char *err,
                               size_t err_len);

/* ---- permissions (addon_perm.c, pure) --------------------------------- */

typedef enum
{
    ADDON_PERM_OK = 0,
    ADDON_PERM_UNKNOWN,         /* not a permission's name               */
    ADDON_PERM_TOO_MANY,        /* a fifth serial:VID:PID                */
} addon_perm_result_t;

/** Grant permission @p name in @p p: `serial`, `serial:VID:PID` (1 to 4
 *  hex digits each), `values.read`, `events.read`, `store`, `secrets`,
 *  `logger`, `sd`, `ble.state`, `ble.scan`, `publish`.
 *  A name given twice is granted once. */
addon_perm_result_t addon_perm_add(addon_perms_t *p, const char *name);

/** Whether @p p lets its add-on open the device @p vid : @p pid. */
bool addon_perm_serial_ok(const addon_perms_t *p, uint16_t vid,
                          uint16_t pid);

/** Name @p i of what @p p grants into @p out (the manifest's spelling,
 *  hex in lower case). false: there is no name @p i. */
bool addon_perm_name(const addon_perms_t *p, unsigned i, char *out,
                     size_t len);

/** The two sets grant the same (ble.scan and ble.connect include ble.state, a
 *  plain `serial` covers every serial:VID:PID): addon_perm_core.c, 2026-12-30. */
bool addon_perms_same(const addon_perms_t *a, const addon_perms_t *b);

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

#define ADDON_CALL_LIMIT_MAX_MS 200   /* the normal class's call limit   */
#define ADDON_STOP_WAIT_MS      3000  /* a stop's wait for the call's end */
/* wall time past the limit and I/O waits for time other tasks took (250 ms
   until 2026-12-28); none for a main file or while a stop waits */
#define ADDON_PREEMPT_GRACE_US  (2000 * 1000)

/**
 * The time a call is charged: its wall time @p wall_us less the I/O waits
 * credited @p io_us. With the addon_run task's own run time in the call
 * @p run_us (< 0: not known), never more than that plus the waits past
 * the credit (@p waits_us: all waits), so only time other tasks took the
 * processor away is left out.
 */
uint32_t addon_cpu_busy(int64_t wall_us, int64_t io_us, int64_t waits_us,
                        int64_t run_us);

/**
 * A call passed its deadline: how much more wall time it gets, or 0 to
 * stop it. @p used_us: its time so far (addon_cpu_busy). It gets what is
 * left of @p limit_us, while its wall time stays within the limit, the
 * I/O waits @p io_us and @p grace_us (ADDON_PREEMPT_GRACE_US or 0).
 */
int64_t addon_deadline_more(int64_t limit_us, int64_t wall_us, int64_t io_us,
                            int64_t used_us, int64_t grace_us);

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

/** (2026-12-24) Crashes in a row, for `auto_disable_crashes`: a crash that
 *  comes ADDON_STREAK_RESET_MS or more after the one before starts the
 *  count again (the add-on ran that long without one). */
#define ADDON_STREAK_RESET_MS   ADDON_CRASH_WINDOW_MS
typedef struct
{
    int64_t last_ms;            /* the last crash (0: none)               */
    uint8_t n;                  /* crashes in a row                       */
} addon_streak_t;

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
    addon_streak_t    streak;              /* crashes in a row (2026-12-24) */
    uint8_t           off_by;              /* addon_off_by_t, when disabled */
    bool              off_saved;           /* its flag file is written      */
    char              replaced[ADDON_VERSION_LEN]; /* its folder was replaced */
    int64_t           started_ms;
    int64_t           restart_ms;          /* 0: none planned             */
    uint32_t          compile_ms;          /* its main file, last start   */
    addon_rate_t      emit_rate;
    uint32_t          emit_dropped;        /* over its rate               */
    struct bvm       *vm;
    bool              over_time;           /* set by the VM hook          */
    bool              oom;                 /* set by the VM hook          */

    /* the hooks (addon_reg.c). The names are written at init and kept by
       the registries; the caches are written by addon_run and read by the
       event_manager task, both under addon_lock() */
    bool              hooked;              /* its entries are registered  */
    char              act_name[ADDON_ACTIONS_PER_ADDON][ADDON_HOOK_NAME_LEN];
    char              vprefix[ADDON_ID_LEN + 1];        /* "<id>."         */
    addon_hstate_t    hs;                  /* statuses, values, handlers,
                                              its run (addon_hooks.h)     */
    addon_setval_t    set[ADDON_SETTINGS_PER_ADDON];    /* saved, at boot  */
    uint8_t           warnings;            /* W lines of this run         */
    bool              undeclared_warned;   /* emit() of an undeclared one */
    int64_t           audit_last_ms;       /* its last audit() record     */
    uint32_t          audits_dropped;      /* audit() over its rate       */
    uint32_t          src_total;           /* source bytes this run: the
                                              main file and load()s       */
    uint32_t          serial_errors;       /* exceptions in its serial
                                              callbacks, since boot       */
    char              serial_why[32];      /* serial.error(): "" none     */
    /* its store (`store`), PSRAM while it runs: kv.json's text */
    char             *kv;
    size_t            kv_len;
    bool              kv_dirty;
    bool              gone_warned;         /* no manifest: W line, once   */
    int64_t           kv_written_ms;

    /* `logger` (addon_bind_logger.c): its name table and write rate, kept
       from boot (a restart does not clear them), the refusals counted */
    addon_logger_t    logger;
    uint32_t          logger_dropped;
    char              logger_why[12];  /* logger.error(): "" none      */

    /* `sd` (addon_sd.c): what its folder holds, scanned on first use */
    addon_sd_acct_t   sd;
    char              sd_why[12];      /* sd.error(): "" none          */
    struct addon_pub *pub;             /* `publish`: PSRAM (addon_publish.h) */
} addon_slot_t;

/* addon_manager.c */
addon_slot_t *addon_slot(uint8_t i);
uint8_t addon_slot_index(const addon_slot_t *s);
size_t addon_slot_count(void);

/** The engine stops @p s for @p why (addon_run only). */
void addon_crash(addon_slot_t *s, addon_reason_t why);

/** addon_run looks at its work now (an action waits). Any task, never
 *  blocks. */
void addon_wake(void);

/** addon_run looks at the serial port now (bytes, a device gone). Any
 *  task, never blocks. */
void addon_wake_serial(void);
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

/** A binding waited @p us for I/O: the deadline moves on by as much and
 *  the CPU share is not charged for it, 500 ms a call at most. */
void addon_vm_io(int64_t us);
bool addon_mgr_stop_wanted(void); /* a stop, remove or disable waits */

/** Run action @p m's handler in @p s's VM (addon_run). */
addon_reason_t addon_vm_action(addon_slot_t *s, const addon_act_msg_t *m);

/** Run @p fn(vm, @p arg) in @p s's VM, under its callback limit and
 *  charged to its CPU share (addon_run). */
typedef void (*addon_vm_fn)(struct bvm *vm, void *arg);
addon_reason_t addon_vm_call(addon_slot_t *s, addon_vm_fn fn, void *arg);

/* addon_bind.c: the add-on's bindings, inside a protected call */
void addon_bind_register(struct bvm *vm);
void addon_bind_forget_timer(struct bvm *vm, uint32_t id);
extern const char ADDON_CB_MAP[];

/** A W line of a binding, "<id>: <what>", ADDON_WARN_MAX a run of the
 *  add-on at most (addon_bind_hooks.c). */
#define ADDON_WARN_MAX 10
void addon_warn(addon_slot_t *s, const char *fmt, ...)
    __attribute__((format(printf, 2, 3)));

/* addon_bind_lib.c: the always-allowed helpers (random_u32, random_bytes,
   clock, crc, sha256, hmac_sha256, ct_equal, audit) and, through
   addon_bind_wire.c, the wire module */
void addon_bind_lib_register(struct bvm *vm);
void addon_bind_wire_register(struct bvm *vm);

/* addon_bind_perm.c: the bindings a permission grants (value, value_age,
   store), registered only when granted; the store's file */
void addon_bind_perm_register(struct bvm *vm, const addon_perms_t *p);

/** Its store read from kv.json (start, before its main file runs). */
void addon_kv_open(addon_slot_t *s);

/** kv.json written when it changed and its last write is 10 s old
 *  (@p force: at once). addon_run, outside any VM call. */
void addon_kv_flush(addon_slot_t *s, bool force);

/** Written if it changed, then its memory freed (a stop). */
void addon_kv_close(addon_slot_t *s);

/* addon_bind_logger.c, addon_bind_sd.c: the modules of the `logger` and `sd`
   permissions (2026-12-18); addon_sd.c: what `sd` does on the card. Each
   operation answers NULL, or the sd.error() word, and keeps it in
   s->sd_why. The pointers they hand out are good until the next call. */
void addon_bind_logger_register(struct bvm *vm);
void addon_bind_sd_register(struct bvm *vm);

typedef struct
{
    char     name[ADDON_SD_NAME_MAX + 1];
    uint32_t size;
} addon_sd_entry_t;

const char *addon_sd_append(addon_slot_t *s, const char *name,
                            const uint8_t *data, size_t len);
const char *addon_sd_write(addon_slot_t *s, const char *name,
                           const uint8_t *data, size_t len);
const char *addon_sd_read(addon_slot_t *s, const char *name, uint32_t off,
                          uint32_t len, const uint8_t **data, size_t *n);
const char *addon_sd_size(addon_slot_t *s, const char *name, uint32_t *size);
const char *addon_sd_remove(addon_slot_t *s, const char *name);
const char *addon_sd_list(addon_slot_t *s, const addon_sd_entry_t **out,
                          size_t *n);
const char *addon_sd_free_bytes(addon_slot_t *s, uint32_t *out);

/* addon_serial.c: the serial port of an add-on (one at a time), through
   usb_acm_cli's claim; addon_bind_serial.c: the `serial` binding */
typedef struct
{
    uint32_t baud;
    uint8_t  bits;                  /* 5 to 8                              */
    char     parity;                /* n o e m s                           */
    uint8_t  stop;                  /* 1, 2, 15 (1.5)                      */
    bool     dtr;
    bool     rts;
    uint32_t idle_ms;               /* 0: no gap marking                   */
} addon_line_t;

extern const char ADDON_SERIAL_MAP[];

/** Open the port for @p s (@p vid / @p pid -1: any its permission
 *  allows). NULL and its number in @p gen, or why not (serial.error()). */
const char *addon_serial_open(addon_slot_t *s, int32_t vid, int32_t pid,
                              const addon_line_t *ln, uint32_t *gen);

/** Port @p gen is @p s's and open. */
bool addon_serial_ok(const addon_slot_t *s, uint32_t gen);

/** NULL, or why nothing was written (timeout, rate, closed). */
const char *addon_serial_write(addon_slot_t *s, uint32_t gen,
                               const uint8_t *data, size_t len,
                               size_t *written);
bool addon_serial_line(addon_slot_t *s, uint32_t gen, uint32_t baud,
                       bool dtr, bool rts);

/** Give port @p gen back. false: it was not open. */
bool addon_serial_close(addon_slot_t *s, uint32_t gen);

/** @p s stops: its port is given back, nothing called (before its VM
 *  is deleted). */
void addon_serial_stopped(addon_slot_t *s);

/** Handler @p key (data, close, attach) set to the value at @p arg (0:
 *  none). */
void addon_serial_handler(struct bvm *vm, const char *key, int arg);

/** The result @p r of a serial callback's be_pcall: an exception is
 *  counted and logged and the add-on goes on. A memory error or its time
 *  limit is thrown on with be_exit() (an inner be_pcall catches it), so
 *  nothing around the call runs on; the flags tell protected_run. Every
 *  nested be_pcall of the engine goes through here. */
void addon_serial_soft(struct bvm *vm, addon_slot_t *s, int r,
                       const char *key);

/** Push serial.info()'s map. */
void addon_serial_push_info(struct bvm *vm);

/** Whether addon_serial_run() has work (addon_run's wait). */
bool addon_serial_waiting(void);

/** Deliver what came, a device gone, a device come (addon_run). */
void addon_serial_run(bool (*stop_waits)(void));

void addon_bind_serial_register(struct bvm *vm);

/* addon_bind_hooks.c: set_status, on_action, set_value, clear_value,
   settings */
void addon_bind_hooks_register(struct bvm *vm);

/** Push the handler's argument: a map of @p m's arguments. */
void addon_bind_push_args(struct bvm *vm, const addon_act_msg_t *m);
extern const char ADDON_ACT_MAP[];

/* addon_reg.c: the hooks' glue */

/** Register @p s's statuses, events, actions, values and settings, all or
 *  none (init, before the settings apply pass). false: @p s is refused,
 *  with the sentence in s->detail. */
bool addon_reg_hooks(addon_slot_t *s);

/** A disabled add-on (2026-12-24): only its settings are registered, the
 *  rest is not. false: refused, s->detail says why. */
bool addon_reg_settings(addon_slot_t *s);

/** @p s stopped, crashed or went to sleep (addon_run, before its VM is
 *  deleted): it takes no more actions, its statuses go false, its values
 *  missing, its handlers go; an action still queued for it is dropped
 *  when addon_run takes it (its generation is old). */
void addon_reg_stopped(addon_slot_t *s);

/** The trampolines' targets (event_manager's task): never a VM, never a
 *  wait beyond the lock. */
bool addon_reg_status(uint8_t k);
esp_err_t addon_reg_action(uint8_t k, const struct cJSON *with);

/** Whether an action waits for addon_run. */
bool addon_reg_actions_waiting(void);

/** Run up to ADDON_ACTQ_LEN waiting actions (addon_run). @p stop_waits:
 *  ask before each, a stop goes first. */
void addon_reg_run_actions(bool (*stop_waits)(void));

/** What GET /api/addons shows of add-on @p i's hooks. */
typedef struct
{
    uint8_t             n_status;
    uint8_t             n_actions;
    uint8_t             n_values;
    bool                hooked;
    addon_status_decl_t status[ADDON_STATUSES_PER_ADDON];
    bool                status_on[ADDON_STATUSES_PER_ADDON];
    char                action[ADDON_ACTIONS_PER_ADDON][ADDON_HOOK_NAME_LEN];
    char                action_label[ADDON_ACTIONS_PER_ADDON][ADDON_LABEL_LEN];
    bool                handler[ADDON_ACTIONS_PER_ADDON];
    addon_value_decl_t  value[ADDON_VALUES_PER_ADDON];
    addon_val_t         val[ADDON_VALUES_PER_ADDON];
    uint32_t            actions_dropped;
    char                settings[ADDON_SETTINGS_NAME_LEN]; /* "" none   */
} addon_hooks_view_t;

void addon_reg_view(uint8_t i, addon_hooks_view_t *out);

/* addon_settings.c */

/** The settings descriptor addon_<id> (none without settings); the
 *  defaults in s->set. */
esp_err_t addon_settings_register(addon_slot_t *s);

/** The descriptor's name for @p slot ("" without one). */
const char *addon_settings_name(uint8_t slot);

/** on_apply of add-on @p slot's descriptor (the trampoline's target). */
esp_err_t addon_settings_apply(uint8_t slot, const struct cJSON *settings);

/* addon_http.c */
esp_err_t addon_http_register(void);

/* addon_http_json.c (pure): an add-on's part of GET /api/addons */
typedef struct
{
    char  *buf;
    size_t cap;
    size_t len;
} addon_out_t;

typedef enum
{
    ADDON_PART_WHOLE = 0,
    ADDON_PART_NO_HOOKS,        /* "hooks_omitted":true: it did not fit  */
    ADDON_PART_NONE,            /* not even that: o->len unchanged       */
} addon_part_t;

/** Add-on @p a's object (with what it offers, @p v) appended to @p o, a
 *  comma first unless @p first. What @p o held before is never cut. */
addon_part_t addon_json_part(addon_out_t *o, const addon_info_t *a,
                             const addon_hooks_view_t *v, bool first);
