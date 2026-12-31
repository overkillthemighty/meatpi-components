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
 * @file addon_ble.h
 * @brief Bluetooth for add-ons, v1 (2026-12-28): link state and one passive
 *        scan. Permissions `ble.state` and `ble.scan`; the Berry module
 *        `ble` is addon_bind_ble.c, the scan's glue addon_ble.c. The pure
 *        parts are host-tested: the advertising-data parser and the UUID
 *        text (addon_ble_parse.c), the filter, the report queue and the
 *        delivery rate (addon_ble_core.c).
 *
 * The NimBLE host task calls on_adv() for every report: it parses, filters
 * and puts the report in a small PSRAM table (a report of an address the
 * table holds replaces it: the latest wins), then wakes addon_run, which
 * delivers at most `max_rate` a second to Berry. The host task never waits
 * on an add-on.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "addon_manager_private.h"

/* ---- UUIDs and the advertising payload (addon_ble_parse.c, pure) -------- */

/** A UUID as 128 bits in the order on the air (least significant byte
 *  first); 16 and 32 bit UUIDs are expanded onto the Bluetooth base. */
typedef struct
{
    uint8_t b[16];
} addon_uuid_t;

#define ADDON_UUID_TEXT_MAX 37  /* 36 + NUL                              */

/** @p raw of 2, 4 or 16 bytes (as on the air) as a UUID. false: other size. */
bool addon_uuid_expand(const uint8_t *raw, size_t n, addon_uuid_t *out);

/** "180F" (4 hex), "0000180F" (8 hex), or the 36 characters
 *  8-4-4-4-12 (32 hex without dashes too), any case. */
bool addon_uuid_parse(const char *text, addon_uuid_t *out);

/** The shortest text: "180F" for a 16 bit one, 8 upper case hex for a 32
 *  bit one, else 8-4-4-4-12 in lower case. */
void addon_uuid_format(const addon_uuid_t *u, char *out, size_t cap);

#define ADDON_AD_MAX        31  /* a legacy payload; the parser takes no more */
#define ADDON_AD_UUIDS_MAX  8   /* kept of a payload's UUIDs                */
#define ADDON_AD_SVC_MAX    4   /* kept of its service data                 */

typedef struct
{
    bool         has_flags;
    uint8_t      flags;
    bool         has_name;
    bool         name_complete;     /* a complete name wins over a short one */
    uint8_t      name_off, name_len;
    uint8_t      n_uuids;           /* every UUID list, expanded             */
    addon_uuid_t uuid[ADDON_AD_UUIDS_MAX];
    uint8_t      n_svc;             /* service data: the UUID and where the
                                       bytes are (offset into the payload)   */
    struct
    {
        addon_uuid_t uuid;
        uint8_t      off, len;
    } svc[ADDON_AD_SVC_MAX];
    bool         has_mfg;           /* manufacturer data, company id first   */
    uint8_t      mfg_off, mfg_len;
} addon_ad_t;

/** Read the AD structures of @p d (@p len bytes, at most ADDON_AD_MAX are
 *  looked at). A zero length ends it, a structure that runs past the end is
 *  dropped with the rest, a list whose length does not fit its UUID size
 *  keeps the whole UUIDs, manufacturer data under 2 bytes is skipped. */
void addon_ad_parse(const uint8_t *d, size_t len, addon_ad_t *out);

/* ---- the filter (addon_ble_core.c, pure) --------------------------------- */

#define ADDON_BLE_F_UUIDS   4
#define ADDON_BLE_PREFIX    15  /* name_prefix: 15 characters at most       */

typedef struct
{
    uint8_t      n_uuids;           /* any of them                           */
    addon_uuid_t uuid[ADDON_BLE_F_UUIDS];
    int32_t      mfg;               /* a company id (0..65535), -1: any      */
    uint8_t      prefix_len;        /* 0: any name                           */
    char         prefix[ADDON_BLE_PREFIX + 1];
    bool         has_rssi;
    int8_t       rssi_min;
} addon_ble_filter_t;

void addon_ble_filter_init(addon_ble_filter_t *f);

/** Every filter that is set must match (the UUIDs: any one of them, in a
 *  UUID list or as service data); none set: every report. @p raw is the
 *  payload @p ad was read from. */
bool addon_ble_match(const addon_ble_filter_t *f, const addon_ad_t *ad,
                     const uint8_t *raw, int8_t rssi);

/* ---- the options of ble.scan (addon_ble_core.c, pure): each check answers
 *      true or the sentence that the binding raises -------------------------- */

typedef enum
{
    ADDON_BO_INT = 0,           /* a whole number: not a fraction          */
    ADDON_BO_BOOL,
    ADDON_BO_LIST,
    ADDON_BO_TEXT,
} addon_bo_kind_t;

#define ADDON_BO_MSG 80
#define ADDON_WARN_LINE 192     /* a W line of an add-on, whole (it was 96) */

/** The W line of a refused scan, "ble.scan refused: <why>", into @p out;
 *  cut only past @p n. @return its length. */
int addon_ble_refused_text(char *out, size_t n, const char *why);

/** The sentence for @p key given as something other than @p kind. */
void addon_ble_opt_type_msg(char *out, size_t n, const char *key,
                            addon_bo_kind_t kind);
/** interval_ms, window_ms, mfg, rssi_min or max_rate within its range. */
bool addon_ble_opt_int_ok(const char *key, int64_t v, char *err, size_t n);
/** @p window_ms within the interval (@p interval_ms 0: the default). */
bool addon_ble_opt_window_ok(uint16_t interval_ms, uint16_t window_ms,
                             char *err, size_t n);
/** uuids (4) or name_prefix (15 characters) of @p count. */
bool addon_ble_opt_count_ok(const char *key, size_t count, char *err, size_t n);
void addon_ble_opt_uuid_msg(char *out, size_t n);

/** The scan @p name (ble_manager's owner) is the one that runs: Bluetooth
 *  says a scan runs (@p on) and @p cur_owner is @p name. */
bool addon_ble_scan_alive(bool on, const char *cur_owner, const char *name);

/* ---- the report table and the delivery rate (pure) ----------------------- */

#define ADDON_BQ_SLOTS      16
#define ADDON_BLE_RATE_DEF  10
#define ADDON_BLE_RATE_MAX  20
#define ADDON_BLE_STATE_GAP_MS 100  /* on_state: one call per 100 ms     */

typedef struct
{
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t  rssi;
    uint8_t len;
    uint8_t data[ADDON_AD_MAX];
    uint8_t event_type;
} addon_ble_rep_t;

typedef struct
{
    addon_ble_rep_t rep[ADDON_BQ_SLOTS];
    uint32_t        seq[ADDON_BQ_SLOTS];    /* arrival order of a held one  */
    bool            used[ADDON_BQ_SLOTS];
    uint32_t        next_seq;
} addon_bq_t;

typedef enum
{
    ADDON_BQ_NEW = 0,       /* kept in a free place                         */
    ADDON_BQ_REPLACED,      /* an address the table holds: the latest kept  */
    ADDON_BQ_FULL,          /* every place holds another address: dropped   */
} addon_bq_put_t;

void addon_bq_reset(addon_bq_t *q);
addon_bq_put_t addon_bq_put(addon_bq_t *q, const addon_ble_rep_t *r);

/** The oldest held report into @p out. false: none. */
bool addon_bq_take(addon_bq_t *q, addon_ble_rep_t *out);
bool addon_bq_pending(const addon_bq_t *q);

typedef struct
{
    int64_t  last_ms;       /* 0: never used                               */
    uint32_t milli_tokens;
} addon_brate_t;

/** A report may be delivered at @p now_ms (@p per_s a second, 1 to
 *  ADDON_BLE_RATE_MAX), and is counted. The bucket holds one token and
 *  starts with one, so no window of a second holds more than @p per_s
 *  deliveries (2026-12-28; it held a second's worth before). */
bool addon_brate_take(addon_brate_t *r, int64_t now_ms, unsigned per_s);

/** Milliseconds until a report may be delivered (0: now). */
uint32_t addon_brate_wait_ms(const addon_brate_t *r, int64_t now_ms,
                             unsigned per_s);

/** Milliseconds until on_state may be called again, @p last_ms being its
 *  last call (0: never). */
uint32_t addon_ble_state_wait_ms(int64_t last_ms, int64_t now_ms);

/* ---- the shared scan (addon_ble_share_core.c, pure; 2026-12-28, v1.1) ------
 * Add-ons share one controller scan, as one owner ("addons") of ble_manager's
 * arbiter. Each add-on is a subscription with its own filter, table and
 * rate; the controller runs the union of their parameters. */

#define ADDON_BLE_SUBS_MAX        4     /* add-ons that share the scan     */
#define ADDON_BLE_REQ_MAX         (ADDON_BLE_SUBS_MAX + 1) /* + the device picker's
                                           request (2026-12-31)            */
#define ADDON_BLE_SEEN            64    /* addresses of the software filter */
#define ADDON_BLE_DEF_INTERVAL_MS 100   /* as ble_manager's defaults       */
#define ADDON_BLE_DEF_WINDOW_MS   30

typedef struct
{
    uint16_t interval_ms;       /* 0: the default (in a request)           */
    uint16_t window_ms;         /* 0: the default                          */
    bool     dup_filter;        /* the controller's duplicate filter       */
} addon_ble_sp_t;

/** @p in with the defaults filled in (what ble_manager would use). */
void addon_ble_sp_resolve(const addon_ble_sp_t *in, addon_ble_sp_t *out);

/** The union of @p n resolved subscriptions: window and interval of the
 *  one with the highest duty (a tie: the shorter interval), the duplicate
 *  filter only if every one asks for it. false: @p n is 0. */
bool addon_ble_sp_merge(const addon_ble_sp_t *subs, size_t n,
                        addon_ble_sp_t *out);
bool addon_ble_sp_same(const addon_ble_sp_t *a, const addon_ble_sp_t *b);

typedef enum
{
    ADDON_BLE_CTL_KEEP = 0,     /* nothing to do                           */
    ADDON_BLE_CTL_START,        /* the first subscription joins            */
    ADDON_BLE_CTL_RESTART,      /* the merged parameters changed           */
    ADDON_BLE_CTL_STOP,         /* the last one left                       */
} addon_ble_ctl_t;

/** What the controller scan needs once the subscriptions are @p subs
 *  (@p n resolved ones): @p running with @p cur now. @p want gets the merged
 *  parameters (unless STOP or KEEP of nothing). */
addon_ble_ctl_t addon_ble_ctl_plan(bool running, const addon_ble_sp_t *cur,
                                   const addon_ble_sp_t *subs, size_t n,
                                   addon_ble_sp_t *want);

/** What a join that the arbiter refused does next, @p was_running being
 *  whether a controller scan ran before it tried a new one, @p put_back_ok
 *  whether starting the old one again worked. */
typedef enum
{
    ADDON_BLE_FAIL_NOTHING = 0, /* no scan ran: nothing to put back        */
    ADDON_BLE_FAIL_PUT_BACK,    /* the old scan runs again                 */
    ADDON_BLE_FAIL_END_ALL,     /* it could not: every subscription ends   */
} addon_ble_fail_t;

addon_ble_fail_t addon_ble_join_failed(bool was_running, bool put_back_ok);

/** NULL when an add-on may join @p subs others; else why not: "this add-on
 *  is scanning already" (@p already), or the cap's sentence. */
const char *addon_ble_join_check(unsigned subs, bool already);

/** A subscription that asks for the duplicate filter gets it from software
 *  when the controller runs without it. */
bool addon_ble_sw_dup(bool sub_dup, bool controller_dup);

/** Each address once per scan, for a subscription: a small set; when full
 *  the oldest is forgotten (so a busy place repeats, it is not cut off). */
typedef struct
{
    uint8_t key[ADDON_BLE_SEEN][7];     /* the address and its type        */
    uint8_t n;
    uint8_t next;                       /* the oldest, once full           */
    uint32_t epoch;                     /* the controller scan it belongs to */
} addon_seen_t;

void addon_seen_reset(addon_seen_t *s);

/** "Once per scan": the set belongs to the controller scan @p epoch (a count
 *  that changes whenever the scan starts, by us or by ble_manager's own
 *  restart); a new epoch empties it. @return true when it was emptied. */
bool addon_seen_epoch(addon_seen_t *s, uint32_t epoch);
/** true: first time (now remembered); false: seen. */
bool addon_seen_add(addon_seen_t *s, const uint8_t addr[6], uint8_t addr_type);

/** The `ble` block (addon_manifest_ble.c): the value of the key `ble`, its
 *  checks once the whole manifest is read, and whether the add-on counts as
 *  a scanner (the block's scan, else any `ble.*` permission). */
esp_err_t addon_manifest_ble_parse(addon_js_t *j, addon_manifest_t *m);
esp_err_t addon_manifest_ble_check(addon_js_t *j, const addon_manifest_t *m);
bool addon_manifest_ble_scans(const addon_manifest_t *m);

/* ---- the combination check (addon_ble_check.c, pure; 2026-12-28) ---------
 * The add-ons together against the Bluetooth settings, before something
 * fails at run time. The scan rows (2026-12-28) and the connection rows
 * (2026-12-30). Install goes ahead on any finding. */

#define ADDON_BC_MAX    8       /* findings at most (scan rows 4, connection rows 4) */
#define ADDON_BLE_LINKS_MAX 2   /* links ble_manager lets add-ons hold     */
#define ADDON_BC_TEXT   400     /* a sentence, 8 ids of 15 twice (2026-12-30) */

typedef enum
{
    ADDON_BC_BLOCK = 0,         /* it will not work                        */
    ADDON_BC_WARN,              /* it will work badly                      */
    ADDON_BC_INFO,              /* good to know                            */
} addon_bc_level_t;

typedef struct
{
    char id[ADDON_ID_LEN];
    bool scan;                  /* counts as a scanner (manifest)          */
    uint8_t conn;               /* addon_ble_conn_t: its connect mode      */
} addon_bc_addon_t;

typedef struct
{
    bool ble_enabled;           /* ble_manager.enabled                     */
    bool lean_profile;          /* the lean RAM profile: no scan cache     */
    bool ap_ble_exclusive;      /* Bluetooth goes off while a station is on
                                   the WiCAN's own Wi-Fi                   */
} addon_bc_env_t;

typedef struct
{
    addon_bc_level_t level;
    char             text[ADDON_BC_TEXT];
} addon_bc_finding_t;

/** The findings for the installed and enabled add-ons @p a (@p n of them),
 *  block rows first; at most @p max (ADDON_BC_MAX holds them all).
 *  @return how many. None when no add-on needs Bluetooth. */
size_t addon_ble_check(const addon_bc_addon_t *a, size_t n,
                       const addon_bc_env_t *env, addon_bc_finding_t *out,
                       size_t max);

/** The same for the list GET /api/addons gives: the add-ons whose state is
 *  not invalid, disabled or removed, each as its `ble_scans` says. */
size_t addon_ble_check_infos(const addon_info_t *list, size_t n,
                             const addon_bc_env_t *env, addon_bc_finding_t *out,
                             size_t max);

/** `,"ble_check":[{"level":..,"text":..}]` (2026-12-28), the findings of
 *  addon_ble_check(); the object's closing brace is the caller's. */
void addon_json_ble_check(addon_out_t *o, const addon_bc_finding_t *f, size_t n);

/** "block", "warn" or "info". */
const char *addon_bc_level_name(addon_bc_level_t level);

/* ---- the scan of an add-on (addon_ble.c, device) --------------------------- */

typedef struct
{
    uint16_t           interval_ms;     /* 0: the default                  */
    uint16_t           window_ms;       /* 0: the default                  */
    addon_ble_filter_t filter;
    uint8_t            max_rate;        /* reports a second, 1..20         */
    bool               dup_filter;      /* the controller's duplicate filter:
                                           false for an add-on by default   */
} addon_ble_scan_cfg_t;

/** Subscribe @p s to the shared scan (the controller scan starts, or is
 *  restarted with the merged parameters). NULL, or the sentence of why not:
 *  the arbiter's, "no memory for the scan", addon_ble_join_check()'s. */
const char *addon_ble_start(addon_slot_t *s, const addon_ble_scan_cfg_t *c);

/** End @p s's subscription (the controller scan stops with the last one,
 *  and is restarted when the merged parameters change). false: none. */
bool addon_ble_stop(addon_slot_t *s);

/** @p s stops, crashes or goes: its scan ends and its handlers are
 *  forgotten, nothing called (before its VM is deleted). */
void addon_ble_stopped(addon_slot_t *s);

/** The add-ons stop (sleep, addon_run): a device picker search ends and the
 *  controller follows the add-ons again (2026-12-31, addon_ble_pick.c). */
void addon_pick_halt(void);

/** The link state's map, as ble.state() returns it. */
void addon_ble_push_state(struct bvm *vm);

/** Handler @p key ("state", "adv") set to the value at @p arg (0: none). */
void addon_ble_handler(struct bvm *vm, addon_slot_t *s, const char *key,
                       int arg);

/** A W line of @p s about its scan, one in 10 s at most of each kind. */
typedef enum
{
    ADDON_NOTE_REFUSED = 0,     /* a scan refused                          */
    ADDON_NOTE_RUN,             /* a scan started or stopped               */
    ADDON_NOTE_CONN,            /* a connect or a request refused (2026-12-30) */
    ADDON_NOTE_NOTCONN,         /* a call with no link                     */
    ADDON_NOTE_CUT,             /* a value cut to 256 bytes                */
    ADDON_NOTE_OPFAIL,          /* a request nobody waits for failed       */
    ADDON_NOTE_KINDS
} addon_note_kind_t;

void addon_ble_note(addon_slot_t *s, addon_note_kind_t kind, const char *fmt,
                    ...) __attribute__((format(printf, 3, 4)));

/** At addon_manager_start: listens to ble_manager when an add-on holds a
 *  ble permission. */
void addon_ble_start_listening(void);

/** Whether addon_ble_run() has work now; the time of the next work later
 *  (false: none); deliveries and on_state calls (addon_run). */
bool addon_ble_waiting(void);
bool addon_ble_due(int64_t *due_ms);
void addon_ble_run(bool (*stop_waits)(void));

/** @p slot's add-on has a subscription. */
bool addon_ble_scanning(uint8_t slot);

/** What an add-on is shown of an advertisement (addon_ble_push.c): the map
 *  is left on the stack. */
void addon_ble_push_adv(struct bvm *vm, const addon_ble_rep_t *r);

/** Add-ons that share the scan now. */
unsigned addon_ble_scanners(void);

/** For GET /api/addons: @p slot's scan (the counts are of its last scan). */
void addon_ble_info(uint8_t slot, bool *scanning, uint32_t *reports,
                    uint32_t *dropped, uint32_t *errors);

void addon_bind_ble_register(struct bvm *vm);
extern const char ADDON_BLE_MAP[];

/* the permission words (addon_perm.c) */
bool addon_perm_ble_state_ok(const addon_perms_t *p);   /* state or scan   */
bool addon_perm_ble_scan_ok(const addon_perms_t *p);
bool addon_perm_ble_connect_ok(const addon_perms_t *p);  /* 2026-12-30; connect or
                                                             connect:picked (2026-12-31) */
/** `ble.connect:picked` without plain `ble.connect` (2026-12-31). */
bool addon_perm_ble_picked_only(const addon_perms_t *p);
