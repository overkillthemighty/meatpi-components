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
 * @file addon_ble_pick.h
 * @brief The Bluetooth device picker (2026-12-31): a `ble_device` setting's
 *        Find device button. The firmware scans for the settings page, not
 *        the add-on (it needs no `ble.scan`, and sees nothing of the
 *        results). The pure rules are addon_ble_pick_core.c (host-tested):
 *        the results table, the filter, the value of a ble_device setting,
 *        the picked-only match, the time limits and the JSON of the answers.
 *        The glue is addon_ble_pick.c (the state, addon_run's service step,
 *        the host task's offer) and addon_ble_pick_http.c (the route).
 *
 * One picker at a time for the whole WiCAN. It joins the add-ons' shared
 * scan (addon_ble.c) as one more request, not as a subscription, and has the
 * priority: a continuous scan while it runs.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "addon_ble.h"

struct httpd_req;

/* ---- limits and sentences ------------------------------------------------------- */

#define ADDON_PICK_DEVICES      20      /* devices of the results table        */
#define ADDON_PICK_NAME_MAX     29      /* characters of a name kept           */
#define ADDON_PICK_RUN_S        30      /* a search ends after this            */
#define ADDON_PICK_WATCH_S      10      /* ... or this long without a GET      */
#define ADDON_PICK_SCAN_MS      20      /* interval = window: the shortest
                                           ble_manager accepts, a continuous scan */
#define ADDON_PICK_WAIT_MS      3000    /* a POST waits this long for addon_run */

#define ADDON_PICK_ERR_OFF  "Bluetooth is off: turn it on under Settings, Bluetooth"
#define ADDON_PICK_ERR_NO_TASK "add-ons are not running: nothing can look for devices"
#define ADDON_PICK_ERR_REPLACED "another settings page started a search"
#define ADDON_PICK_ERR_ENDED "Bluetooth ended the scan"
#define ADDON_PICK_ERR_KEY \
    "the request needs a key: the key of a ble_device setting"
#define ADDON_PICK_ERR_NO_MEM "no memory for the answer: try again"
#define ADDON_PICK_ERR_LATE "the scan did not start in time: try again"
/* the sentences of ble.connect while the picker runs and for a picked-only add-on */
#define ADDON_CONN_ERR_PICKING \
    "not now, the settings page is looking for devices (at most 30 s)"
#define ADDON_CONN_ERR_PICKED_ONLY \
    "this add-on may connect only to the devices picked in its settings"

/* ---- the value of a ble_device setting (pure) ----------------------------------- */

/** "" or an address "aa:bb:cc:dd:ee:ff" (any case) with an optional " public" or
 *  " random": the whole text is the value, 24 characters at most. */
bool addon_pick_value_ok(const char *v);

/** The address of @p v and its type (0 public, 1 random, -1 none said). false
 *  for "" and for anything addon_pick_value_ok() refuses. */
bool addon_pick_value_parse(const char *v, uint8_t addr[6], int *atype);

/** The ble.connect:picked rule: @p addr equals the address of one of the @p n
 *  values (an empty or invalid value never matches). */
bool addon_pick_allowed(const uint8_t addr[6], const char *const *vals, size_t n);

/** "aa:bb:cc:dd:ee:ff" in lower case, into @p out (18 bytes at least). */
void addon_pick_addr_text(char *out, size_t n, const uint8_t addr[6]);

/** The setting key's filter among @p h's ble_device settings: index in
 *  h->pick, or -1 when @p key is not a ble_device setting. */
int addon_pick_find(const addon_hooks_t *h, const char *key);

/** "<key> is not a ble_device setting of <id>" (400). */
void addon_pick_msg_not_device(char *out, size_t n, const char *key, const char *id);

/* ---- the results table (pure) ---------------------------------------------------- */

typedef struct
{
    uint8_t addr[6];
    uint8_t addr_type;
    int8_t  rssi;                       /* the strongest seen                  */
    char    name[ADDON_PICK_NAME_MAX + 1]; /* kept once seen                   */
} addon_pick_dev_t;

typedef struct
{
    addon_pick_dev_t dev[ADDON_PICK_DEVICES];
    uint8_t          n;
} addon_pick_table_t;

typedef enum
{
    ADDON_PICK_PUT_ADDED = 0,
    ADDON_PICK_PUT_UPDATED,             /* a device held: RSSI and name           */
    ADDON_PICK_PUT_REPLACED,            /* full: it took the weakest one's place  */
    ADDON_PICK_PUT_DROPPED,             /* full and not stronger than the weakest */
} addon_pick_put_t;

void addon_pick_table_reset(addon_pick_table_t *t);

/** A report that matched. @p name (NULL: none) of @p name_len bytes is cut at
 *  29 and shown as printable ASCII only (anything else becomes '?'). */
addon_pick_put_t addon_pick_table_put(addon_pick_table_t *t, const uint8_t addr[6],
                                      uint8_t addr_type, int8_t rssi,
                                      const char *name, size_t name_len);

/** The indexes of @p t's devices, strongest first (a tie: the one seen first),
 *  into @p order (ADDON_PICK_DEVICES places). @return how many. */
size_t addon_pick_table_order(const addon_pick_table_t *t, uint8_t *order);

/** Whether an advertisement @p ad (of the payload @p raw) matches @p f: its
 *  name starts with the prefix (any case, complete or short name) and it lists
 *  one of the UUIDs (in a list or as service data); both when both are given;
 *  neither: every device. */
bool addon_pick_match(const addon_pick_decl_t *f, const addon_ad_t *ad,
                      const uint8_t *raw);

/** The picker's scan request, defaults filled in: passive, 20 ms of 20 ms, the
 *  controller's duplicate filter off (RSSI and names keep updating). */
void addon_pick_scan_params(addon_ble_sp_t *out);

/* ---- time (pure) ------------------------------------------------------------------ */

typedef enum
{
    ADDON_PICK_GOING = 0,
    ADDON_PICK_TIMEOUT,                 /* 30 s are over                          */
    ADDON_PICK_IDLE,                    /* no GET for 10 s: the page is gone      */
} addon_pick_end_t;

addon_pick_end_t addon_pick_ended(int64_t now_ms, int64_t deadline_ms,
                                  int64_t last_poll_ms);

/** Seconds left to @p deadline_ms, rounded up; 0 when over. */
uint32_t addon_pick_left_s(int64_t now_ms, int64_t deadline_ms);

/* A POST's request, judged by the sequence numbers (2026-12-31): @p seq is the
   request, @p latest_seq the newest one made, @p abandoned_seq the one a POST
   gave up waiting for (0: none). */
typedef enum
{
    ADDON_PICK_REQ_LIVE = 0,            /* go on                                  */
    ADDON_PICK_REQ_ABANDONED,           /* its POST gave up: no search must run   */
    ADDON_PICK_REQ_REPLACED,            /* a newer request came                   */
} addon_pick_fate_t;

addon_pick_fate_t addon_pick_req_fate(uint32_t seq, uint32_t latest_seq,
                                      uint32_t abandoned_seq);

/** addon_run takes the request: one is waiting (@p pending) and its POST has
 *  not given up on it. */
bool addon_pick_req_takeable(bool pending, uint32_t seq, uint32_t abandoned_seq);

/* ---- the answers (pure) ------------------------------------------------------------ */

/** What GET shows of the picker. */
typedef struct
{
    bool        scanning;
    const char *key;                    /* NULL: none of this add-on's            */
    uint32_t    left_s;
    const char *error;                  /* NULL or "": none                       */
    const addon_pick_table_t *table;    /* NULL: no devices                       */
} addon_pick_view_t;

/** {"scanning":..,["key":..,"left_s":..,]["error":..,]"devices":[..]} into
 *  @p out. @return the length, or 0 when it did not fit (ADDON_PICK_JSON_MAX holds
 *  the worst case). */
size_t addon_pick_json(char *out, size_t cap, const addon_pick_view_t *v);

#define ADDON_PICK_JSON_MAX 4096

/** The 202 of a POST: {"scanning":true,"key":..,"left_s":..}. */
size_t addon_pick_json_started(char *out, size_t cap, const char *key, uint32_t left_s);

/* ---- the glue (addon_ble_pick.c) ------------------------------------------------------ */

/** The picker is scanning now (any task; for the gate of ble.connect). */
bool addon_pick_active(void);

/** The host task: offer a report to the picker (when it runs). @p raw is the
 *  payload and @p ad the same parsed. Bounded work under ble_mux, never blocks. */
void addon_pick_offer(const uint8_t addr[6], uint8_t addr_type, int8_t rssi,
                      const uint8_t *raw, const addon_ad_t *ad);

/** addon_run: start or stop as requested, end it when its time is over. */
void addon_pick_service(void);
bool addon_pick_waiting(void);          /* a request waits, or the time is up     */
bool addon_pick_due(int64_t *due_ms);   /* the time of its next end               */

/** The shared scan ended behind our back (addon_run): the picker ends with
 *  @p why as its error. */
void addon_pick_scan_ended(const char *why);

/** NULL when a search can start, else the sentence of the 409: Bluetooth off or
 *  not ready (any task). The memory profile is the arbiter's to refuse. */
const char *addon_pick_ready(void);

/** POST: a search of add-on @p slot for setting @p key with filter @p f, replacing
 *  any search. Waits up to ADDON_PICK_WAIT_MS for addon_run to start the scan.
 *  true: it runs. false: the sentence is in @p err (the arbiter's, or that it
 *  did not start in time). */
bool addon_pick_start(uint8_t slot, const char *key, const addon_pick_decl_t *f,
                      char *err, size_t n);

/** DELETE: the search of add-on @p slot ends and its results go (another
 *  add-on's search is left alone). */
void addon_pick_stop(uint8_t slot);

/** GET: what add-on @p slot's page is shown, and the page counts as watching. */
typedef struct
{
    addon_pick_view_t  v;
    addon_pick_table_t tab;
    char               key[ADDON_KEY_LEN];
    char               err[160];
} addon_pick_snap_t;

void addon_pick_snapshot(uint8_t slot, addon_pick_snap_t *s);

/** ble.connect:picked for @p s: @p addr is one of its own ble_device values as
 *  applied (addon_lock). */
bool addon_pick_slot_allows(const addon_slot_t *s, const uint8_t addr[6]);

/* the route /api/addons/<id>/find (addon_ble_pick_http.c) */
esp_err_t addon_pick_post(struct httpd_req *req, const char *id);
esp_err_t addon_pick_get(struct httpd_req *req, const char *id);
esp_err_t addon_pick_delete(struct httpd_req *req, const char *id);

/* addon_ble.c: the picker's side of the shared scan (addon_run only) */
const char *addon_ble_pick_join(void);  /* NULL, or the arbiter's sentence        */
void addon_ble_pick_leave(void);        /* the controller follows the add-ons     */
bool addon_ble_pick_joined(void);
