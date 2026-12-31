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
 * @file addon_hooks.h
 * @brief What an add-on offers the firmware (its hooks, read from its
 *        manifest) and the hooks' pure core (addon_hooks.c): what fits,
 *        the names, the value cache, the action queue, the state of a
 *        run as the readers and the rules see it. Host-tested. Included
 *        by addon_manager_private.h, after the limits.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "addon_ble_decl.h"      /* the manifest's `ble` block, a member of addon_manifest_t */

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
#define ADDON_ACTIONS_MAX         16
#define ADDON_PREFIXES_MAX        8     /* value readers: one an add-on  */
#define ADDON_SOURCES_MAX         8     /* declared events               */
#define ADDON_LABEL_LEN           32    /* 31 characters + NUL           */
#define ADDON_UNIT_LEN            8
#define ADDON_VAL_STR_LEN         48    /* a value's text, as an event's */
#define ADDON_SET_STR_DEFAULT     63    /* a string setting's max_len    */
#define ADDON_SET_STR_MAX         600   /* the longest max_len           */
#define ADDON_SET_DEFS_LEN        1024  /* an add-on's string defaults   */
#define ADDON_SET_DEV_LEN         24    /* a ble_device value: "aa:bb:cc:dd:ee:ff random" */
/* A save PUTs the whole settings object, and api_http reads a PUT body of
   API_PUT_BODY_MAX (8192, api_http.c:49, private to that file) at most:
   the settings' JSON at worst keeps 1 KB of it spare. */
#define ADDON_SET_PUT_BODY_MAX    8192  /* = API_PUT_BODY_MAX            */
#define ADDON_SET_JSON_MAX        (ADDON_SET_PUT_BODY_MAX - 1024)
#define ADDON_HOOK_NAME_LEN       32    /* "<id>.<name>"                 */
#define ADDON_SETTINGS_NAME_LEN   24    /* "addon_<id>"                  */
#define ADDON_ARGS_MAX            8     /* `with` members to a handler   */
#define ADDON_ACTQ_LEN            16    /* actions waiting for addon_run */
/* 2026-12-28: the texts of an action's arguments (a mesh reply is up to
   ~200 bytes) live in a pool of the queued message, not in each argument */
#define ADDON_ARG_TEXT_MAX        255   /* bytes of one text argument    */
#define ADDON_ARG_POOL_LEN        512   /* all of an action's texts, NULs
                                           included                       */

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
    ADDON_SET_BLE_DEVICE,                 /* 2026-12-31: a string of 24 at most,
                                             "" or an address (the picker)   */
} addon_set_type_t;

/** A setting whose value is a text: a string, or a ble_device (2026-12-31). */
static inline bool addon_set_is_text(uint8_t type)
{
    return type == ADDON_SET_STRING || type == ADDON_SET_BLE_DEVICE;
}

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
    uint16_t max_len;                     /* STRING: 1 to 600, 63; BLE_DEVICE: 24 */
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
    /* 2026-12-31: the filters of the ble_device settings (n_pick of them) */
    addon_pick_decl_t    pick[ADDON_PICK_PER_ADDON];
    uint8_t              n_pick;
} addon_hooks_t;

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

/** One argument of an action. A text (ADDON_VAL_STR) is not held here:
 *  v.off is where it starts in the message's text pool. */
typedef struct
{
    char        key[ADDON_KEY_LEN];
    uint8_t     type;           /* addon_val_type_t                      */
    union
    {
        int64_t  i;
        double   f;
        bool     b;
        uint16_t off;           /* ADDON_VAL_STR: into the pool          */
    } v;
} addon_arg_t;

/**
 * A rule's rendered `with` object into @p out (up to @p max members):
 * texts, numbers (whole ones as integers) and bools. Texts are copied
 * into @p pool (@p pool_len bytes, ADDON_ARG_POOL_LEN for a message),
 * NUL ended, each ADDON_ARG_TEXT_MAX bytes at most and no more than the
 * pool has room for: a longer one is cut at a UTF-8 character boundary
 * (2026-12-28). When the pool has no room even for an empty text the
 * argument is left out. Objects, lists, nulls and keys longer than 15
 * characters are left out too. @return how many. Reads the cJSON only
 * (allocates nothing).
 */
struct cJSON;
size_t addon_args_from_json(const struct cJSON *with, addon_arg_t *out,
                            size_t max, char *pool, size_t pool_len);

/** The text of a ADDON_VAL_STR argument, in the pool it was filled from. */
static inline const char *addon_arg_text(const addon_arg_t *a,
                                         const char *pool)
{
    return pool + a->v.off;
}

/** One action on its way to addon_run. */
typedef struct
{
    uint8_t     slot;           /* the add-on                            */
    uint8_t     action;         /* its manifest's index                  */
    uint8_t     n;
    uint32_t    gen;            /* the add-on's run it was meant for     */
    addon_arg_t args[ADDON_ARGS_MAX];
    char        text[ADDON_ARG_POOL_LEN];   /* the args' texts, NUL ended */
} addon_act_msg_t;

/* An entry of the queue: claimed and filled by the event_manager task,
   taken and copied by addon_run. Only the claim, the commit, the take and
   the release are made under addon_lock(); the copies are made outside it,
   on an entry no one else may touch in that state. */
typedef enum
{
    ADDON_ACTQ_FREE = 0,
    ADDON_ACTQ_FILLING,         /* claimed: its sender copies into it    */
    ADDON_ACTQ_READY,           /* addon_run may take it                 */
    ADDON_ACTQ_TAKING,          /* addon_run copies it out               */
} addon_actq_state_t;

/** The actions waiting for addon_run: a FIFO that never blocks. */
typedef struct
{
    addon_act_msg_t q[ADDON_ACTQ_LEN];
    uint8_t         state[ADDON_ACTQ_LEN];  /* addon_actq_state_t        */
    uint8_t         head;
    uint8_t         n;          /* entries in any state but FREE         */
} addon_actq_t;

/** An entry for a new action (FILLING), its index; -1: the queue is full
 *  (the action is dropped, the caller counts it). */
int addon_actq_claim(addon_actq_t *q);

/** Entry @p idx is filled (READY). true: it is the oldest, so addon_run
 *  may have found nothing ready and must be woken. */
bool addon_actq_commit(addon_actq_t *q, int idx);

/** The oldest entry when it is READY (now TAKING), its index; -1 when
 *  none waits or the oldest is still being filled. */
int addon_actq_take(addon_actq_t *q);

/** The TAKING entry was copied out: it is FREE again. */
void addon_actq_release(addon_actq_t *q);

/** Whether addon_actq_take() would give an entry. */
bool addon_actq_ready(const addon_actq_t *q);

/* ---- a run of the add-on, as the readers and the rules see it ---------- */

/** What the running add-on left for the readers and what decides whether
 *  an action reaches it. Lives in its slot; every call below is made under
 *  addon_lock() and touches a few bytes. */
typedef struct
{
    bool        status_on[ADDON_STATUSES_PER_ADDON];
    addon_val_t val[ADDON_VALUES_PER_ADDON];
    uint32_t    gen;            /* its run: +1 at every stop             */
    uint32_t    actions_dropped; /* since boot                           */
    uint8_t     handlers;       /* a bit an action: on_action() named fn */
    bool        live;           /* takes actions: from its start to the
                                   first step of a stop                  */
} addon_hstate_t;

/** The add-on runs: it takes actions from now on. */
void addon_hs_start(addon_hstate_t *hs);

/**
 * A rule's action @p action for add-on @p slot: an entry of @p q claimed
 * for it (*idx), its slot, action and the run it is for written. The
 * caller fills its arguments, then commits it.
 * @return ESP_OK; ESP_ERR_INVALID_STATE while the add-on does not run
 *         (not counted: the rule's log line says so); ESP_ERR_NOT_FOUND
 *         without its handler, ESP_ERR_NO_MEM with the queue full (both
 *         counted in actions_dropped).
 */
esp_err_t addon_hs_enqueue(addon_hstate_t *hs, addon_actq_t *q, uint8_t slot,
                           uint8_t action, int *idx);

/** May an action meant for run @p gen run now? false (and counted) when
 *  that run ended, or there is no VM. */
bool addon_hs_current(addon_hstate_t *hs, uint32_t gen, bool has_vm);

/** Status @p i set to @p on. true: it changed (the glue hints the
 *  event_manager). */
bool addon_hs_set_status(addon_hstate_t *hs, uint8_t i, bool on);

/**
 * The first step of a stop: no more actions, the run's generation moves
 * on (an action still queued for it is dropped when taken), the handlers
 * are forgotten, every status goes false and every value missing.
 * @p hint gets the indexes of the first @p n_status statuses that were on
 * (the glue announces their edges). @return how many.
 */
uint8_t addon_hs_stop(addon_hstate_t *hs, uint8_t n_status, uint8_t *hint);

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

/** The longest JSON object the settings of @p h can make (what a save
 *  sends): compact, an int as long as -2147483648, each byte of a text
 *  escaped as two (a quote, a backslash, a newline; a text of other
 *  control characters, at six, is not counted on). */
size_t addon_settings_json_worst(const addon_hooks_t *h);
