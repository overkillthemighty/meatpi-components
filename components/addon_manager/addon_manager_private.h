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
 *        addon_reg.c, addon_tramp.c, addon_settings.c, addon_http.c) runs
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

/* ---- what an add-on offers the firmware (Phase 3: the hooks) ---------- */

#define ADDON_STATUSES_PER_ADDON  4
#define ADDON_EVENTS_PER_ADDON    8
#define ADDON_ACTIONS_PER_ADDON   4
#define ADDON_VALUES_PER_ADDON    16
#define ADDON_SETTINGS_PER_ADDON  24
/* the engine's totals, all add-ons together: a status and an action take
   a trampoline each (addon_tramp.c), and the firmware keeps the rest of
   its registries */
#define ADDON_STATUSES_MAX        8
#define ADDON_ACTIONS_MAX         8
#define ADDON_PREFIXES_MAX        8     /* value readers: one an add-on  */
#define ADDON_SOURCES_MAX         8     /* declared events               */
#define ADDON_LABEL_LEN           32    /* 31 characters + NUL           */
#define ADDON_UNIT_LEN            8
#define ADDON_VAL_STR_LEN         48    /* a value's text, as an event's */
#define ADDON_SET_STR_DEFAULT     63    /* a string setting's max_len    */
#define ADDON_SET_STR_MAX         600   /* the longest max_len           */
#define ADDON_SET_DEFS_LEN        1024  /* an add-on's string defaults   */
#define ADDON_HOOK_NAME_LEN       32    /* "<id>.<name>"                 */
#define ADDON_SETTINGS_NAME_LEN   24    /* "addon_<id>"                  */
#define ADDON_ARGS_MAX            8     /* `with` members to a handler   */
#define ADDON_ACTQ_LEN            16    /* actions waiting for addon_run */

typedef struct
{
    char id[ADDON_KEY_LEN];
    char label[ADDON_LABEL_LEN];
} addon_status_decl_t;

typedef struct
{
    char name[ADDON_KEY_LEN];
    char label[ADDON_LABEL_LEN];
} addon_action_decl_t;

typedef struct
{
    char name[ADDON_KEY_LEN];
    char unit[ADDON_UNIT_LEN];
} addon_value_decl_t;

typedef enum
{
    ADDON_SET_INT = 0,
    ADDON_SET_BOOL,
    ADDON_SET_STRING,
} addon_set_type_t;

typedef struct
{
    char     key[ADDON_KEY_LEN];
    char     label[ADDON_LABEL_LEN];
    uint8_t  type;                        /* addon_set_type_t            */
    bool     has_min;
    bool     has_max;
    int32_t  min;
    int32_t  max;
    int32_t  def_int;
    bool     def_bool;
    uint16_t max_len;                     /* STRING: 1 to 600, 63        */
    uint16_t def_off;                     /* STRING: its default in defs */
} addon_setting_decl_t;

typedef struct
{
    addon_status_decl_t  status[ADDON_STATUSES_PER_ADDON];
    char                 event[ADDON_EVENTS_PER_ADDON][ADDON_KEY_LEN];
    addon_action_decl_t  action[ADDON_ACTIONS_PER_ADDON];
    addon_value_decl_t   value[ADDON_VALUES_PER_ADDON];
    addon_setting_decl_t setting[ADDON_SETTINGS_PER_ADDON];
    /* the string settings' defaults, one after the other (defs[0] is ""):
       the manifest pays only for what it says */
    char                 defs[ADDON_SET_DEFS_LEN];
    uint16_t             defs_used;
    uint8_t              n_status;
    uint8_t              n_events;
    uint8_t              n_actions;
    uint8_t              n_values;
    uint8_t              n_settings;
} addon_hooks_t;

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

/* ---- the hook keys of the manifest (addon_manifest_hooks.c and
 *      addon_manifest_settings.c, pure) ---------------------------------- */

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

/* ---- the hooks' pure core (addon_hooks.c) ------------------------------ */

/** What an add-on asks of each registry, or what is free in it. */
typedef struct
{
    uint16_t sources;           /* declared events                       */
    uint16_t actions;
    uint16_t values;            /* value readers: 1 for all its values   */
    uint16_t statuses;
    uint16_t settings;          /* settings descriptors: 0 or 1          */
} addon_room_t;

/** What @p h takes in each registry. */
void addon_hooks_need(const addon_hooks_t *h, addon_room_t *need);

/**
 * Whether @p h fits in @p room as a whole. false: @p err holds one
 * sentence naming the first registry it did not fit in ("statuses: the
 * firmware has room for 3 more, this asks for 4").
 */
bool addon_hooks_fit(const addon_hooks_t *h, const addon_room_t *room,
                     char *err, size_t err_len);

/** Each field the smaller of @p a and @p b. */
void addon_room_min(addon_room_t *a, const addon_room_t *b);

/** "<id>.<name>" into @p out. false: it did not fit. */
bool addon_hook_name(char *out, size_t len, const char *id,
                     const char *name);

/** The index of value @p full ("<id>.<name>") among @p h's values, -1
 *  when it is not one of add-on @p id's. */
int addon_value_index(const addon_hooks_t *h, const char *id,
                      const char *full);

typedef enum
{
    ADDON_VAL_NONE = 0,         /* missing: readers see not-found        */
    ADDON_VAL_INT,
    ADDON_VAL_REAL,
    ADDON_VAL_BOOL,
    ADDON_VAL_STR,
} addon_val_type_t;

typedef struct
{
    uint8_t type;               /* addon_val_type_t                      */
    union
    {
        int64_t i;
        double  f;
        bool    b;
        char    s[ADDON_VAL_STR_LEN];
    } v;
} addon_val_t;

/** The text a reader gets (templates paste it as is): ESP_ERR_NOT_FOUND
 *  for a missing value. */
esp_err_t addon_val_render(const addon_val_t *v, char *out, size_t len);

typedef struct
{
    char        key[ADDON_KEY_LEN];
    addon_val_t val;
} addon_arg_t;

/**
 * A rule's rendered `with` object into @p out (up to @p max members):
 * texts (47 characters at most), numbers (whole ones as integers) and
 * bools. Objects, lists, nulls and keys longer than 15 characters are
 * left out. @return how many. Reads the cJSON only (allocates nothing).
 */
struct cJSON;
size_t addon_args_from_json(const struct cJSON *with, addon_arg_t *out,
                            size_t max);

/** One action on its way to addon_run. */
typedef struct
{
    uint8_t     slot;           /* the add-on                            */
    uint8_t     action;         /* its manifest's index                  */
    uint8_t     n;
    uint32_t    gen;            /* the add-on's run it was meant for     */
    addon_arg_t args[ADDON_ARGS_MAX];
} addon_act_msg_t;

/** The actions waiting for addon_run: a FIFO that never blocks. */
typedef struct
{
    addon_act_msg_t q[ADDON_ACTQ_LEN];
    uint8_t         head;
    uint8_t         n;
} addon_actq_t;

/** Queue @p m. false: the queue is full, the action is dropped (the
 *  caller counts it). */
bool addon_actq_push(addon_actq_t *q, const addon_act_msg_t *m);

/** The oldest action into @p out. false: none waits. */
bool addon_actq_pop(addon_actq_t *q, addon_act_msg_t *out);

/** A setting's value, as settings() hands it to the add-on. A string's
 *  text lives in a PSRAM block of the add-on's own, max_len + 1 bytes for
 *  each string setting (addon_settings.c), allocated at init. */
typedef struct
{
    int32_t  i;
    bool     b;
    char    *s;                 /* STRING: max_len + 1 bytes, or NULL    */
} addon_setval_t;

/** Setting @p d's default text (strings): "" for the others. */
const char *addon_setting_default_str(const addon_hooks_t *h,
                                      const addon_setting_decl_t *d);

/** Setting @p d's default into @p out (a string into out->s, which holds
 *  d->max_len + 1 bytes, when it is not NULL). */
void addon_setval_default(const addon_hooks_t *h,
                          const addon_setting_decl_t *d, addon_setval_t *out);

/** The bytes of PSRAM the string settings of @p h take (0: none). */
size_t addon_settings_text_size(const addon_hooks_t *h);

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

    /* the hooks (addon_reg.c). The names are written at init and kept by
       the registries; the caches are written by addon_run and read by the
       event_manager task, both under addon_lock() */
    bool              hooked;              /* its entries are registered  */
    char              act_name[ADDON_ACTIONS_PER_ADDON][ADDON_HOOK_NAME_LEN];
    char              vprefix[ADDON_ID_LEN + 1];        /* "<id>."         */
    bool              status_on[ADDON_STATUSES_PER_ADDON];
    addon_val_t       val[ADDON_VALUES_PER_ADDON];
    addon_setval_t    set[ADDON_SETTINGS_PER_ADDON];    /* saved, at boot  */
    uint8_t           handlers;            /* a bit an action: fn is set  */
    uint32_t          gen;                 /* its run: +1 at every stop   */
    bool              live;                /* takes actions: from its start
                                              to the first step of a stop */
    uint32_t          actions_dropped;     /* since boot                  */
    uint8_t           warnings;            /* W lines of this run         */
    bool              undeclared_warned;   /* emit() of an undeclared one */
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

/** Run action @p m's handler in @p s's VM (addon_run). */
addon_reason_t addon_vm_action(addon_slot_t *s, const addon_act_msg_t *m);

/* addon_bind.c: the add-on's bindings, inside a protected call */
void addon_bind_register(struct bvm *vm);
void addon_bind_forget_timer(struct bvm *vm, uint32_t id);
extern const char ADDON_CB_MAP[];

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
