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
 * @file addon_ble_conn.h
 * @brief Bluetooth connections for add-ons (2026-12-30, round 2): the
 *        permission `ble.connect`, the manifest's `connect` lease or long, and
 *        the Berry calls ble.connect, read, write, subscribe, unsubscribe,
 *        disconnect, connected and on_disconnect (and, 2026-12-31, services).
 *        addon_ble_conn.c is the
 *        device glue (one link per add-on, the lease, the events from
 *        ble_manager's central, delivered on addon_run), addon_bind_ble_conn.c
 *        the Berry calls; addon_ble_conn_core.c is pure and host-tested: the
 *        lease and every_s timing, the gate of a connect, the event queue's
 *        rules, the table of the requests waiting, the subscriptions, the
 *        address-type hints of the scan, the options and their sentences.
 *
 * The central's callback runs on the NimBLE host task: it copies the event
 * into a small PSRAM queue of the add-on and wakes addon_run, never more. Each
 * event is delivered on addon_run under the add-on's deadline and CPU share.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "addon_ble.h"
#include "addon_ble_disc.h"

/* ---- limits ---------------------------------------------------------------- */

#define ADDON_CONN_Q            8       /* events waiting per add-on            */
#define ADDON_CONN_DATA         256     /* bytes of a value an event keeps      */
#define ADDON_CONN_OPS          6       /* requests waiting for their event     */
#define ADDON_CONN_SUBS         8       /* characteristics one add-on subscribes */
#define ADDON_CONN_HINTS        8       /* scan reports whose address type is kept */
#define ADDON_CONN_TIMEOUT_DEF_MS 5000
#define ADDON_CONN_TIMEOUT_MIN_MS 1000
#define ADDON_CONN_TIMEOUT_MAX_MS 10000
#define ADDON_CONN_MTU_WISH     247     /* ble_manager's top; its own build limit applies */
#define ADDON_CONN_KEY_MAX      80      /* a key of the callback map             */

#define ADDON_CONN_LEASE_GRACE_MS 1000  /* a lease waits this long for events queued */

/* a DOWN or FAILED always has room (2026-12-30): the queue can hold, besides the
   waiting notifications (they make room), at most one answer for each request
   of the table, the UP and the DOWN or FAILED */
_Static_assert(ADDON_CONN_OPS + 2 <= ADDON_CONN_Q, "a DOWN needs a place in the queue");

/* ---- timing (pure) ----------------------------------------------------------- */

/** Seconds, rounded up, until a connect is allowed: @p every_s after the
 *  previous attempt began at @p last_ms (negative: none yet). 0: now. A clock
 *  that went back counts as no time passed. */
uint32_t addon_conn_every_wait_s(int64_t last_ms, int64_t now_ms, uint32_t every_s);
/** The lease ends @p lease_s after the link came up. */
int64_t addon_conn_lease_end_ms(int64_t up_ms, uint16_t lease_s);

/** Why a connect is refused before ble_manager is asked, or NULL: the
 *  sentence goes to @p why (the W line's "<why>"). In this order: the
 *  permission, a connection held already (@p busy), the device picker running
 *  (@p picking, 2026-12-31), every_s. */
bool addon_conn_gate(bool perm, bool busy, bool picking, int64_t last_ms,
                     int64_t now_ms, uint32_t every_s, char *why, size_t n);

/* ---- how a link ended, and why a connect failed (pure) ---------------------------- */

typedef enum
{
    ADDON_CONN_END_NONE = 0,    /* nobody on our side asked                 */
    ADDON_CONN_END_LEASE,       /* lease_s ran out                          */
    ADDON_CONN_END_CLOSED,      /* ble.disconnect(), or the queue overflowed */
} addon_conn_end_t;

/** The reason of on_disconnect: "pairing_refused" or "bluetooth_off" (the
 *  central's status words, @p status_word), else "lease_over" or "closed"
 *  when we asked, else "timeout" for the HCI supervision timeout (0x08), else
 *  "peer". */
const char *addon_conn_down_reason(addon_conn_end_t ours, const char *status_word,
                                   uint8_t hci);
/** info.reason of a failed connect: the central's word (`timeout`, `no_room`,
 *  `cancelled`, `bluetooth_off`, `connect_failed`, with the HCI reason when it
 *  has one). */
void addon_conn_fail_text(const char *status_word, uint8_t hci, char *out, size_t n);

/* ---- the events of a link (pure) ---------------------------------------------------- */

typedef enum
{
    ADDON_CEV_UP = 0,
    ADDON_CEV_FAILED,
    ADDON_CEV_DOWN,
    ADDON_CEV_READ,
    ADDON_CEV_WRITTEN,
    ADDON_CEV_NOTIFY,
    ADDON_CEV_SUBSCRIBED,
    ADDON_CEV_DISCOVERED,       /* 2026-12-31: len entries are in the connection's
                                   buffer; cut: the list was cut               */
} addon_cev_kind_t;

typedef struct
{
    uint8_t  kind;              /* addon_cev_kind_t                         */
    bool     cut;               /* the value was longer than ADDON_CONN_DATA */
    bool     stream;            /* NOTIFY of a stream subscription: never replaced (2026-12-31) */
    bool     gap;               /* NOTIFY, set by addon_cq_take: one of this characteristic
                                   was replaced or dropped before it (2026-12-31) */
    uint8_t  reason;            /* DOWN, FAILED: the HCI reason             */
    uint16_t mtu;               /* UP                                       */
    uint16_t len;               /* bytes in data                            */
    uint16_t full_len;          /* bytes the device sent                    */
    uint32_t op;
    int      status;            /* 0, or the central's status               */
    uint8_t  svc[16], chr[16];
    uint8_t  data[ADDON_CONN_DATA];
} addon_cev_t;

/** Sets @p ev's value from @p d (@p n bytes), cut to ADDON_CONN_DATA. */
void addon_cev_set_data(addon_cev_t *ev, const uint8_t *d, size_t n);

/* the characteristics an add-on subscribed (the functions are below): defined here, the
   queue's put reads it */
typedef struct
{
    bool    used;
    bool    stream;             /* 2026-12-31: notifications queue in order, none replaced */
    uint8_t svc[16], chr[16];
} addon_csub_t;

typedef struct
{
    addon_csub_t e[ADDON_CONN_SUBS];
} addon_csubs_t;

/* 2026-12-31: a characteristic that lost a notification and has not had one
   delivered since (the gap the next one reports) */
typedef struct
{
    bool    used;
    uint8_t svc[16], chr[16];
} addon_cgap_t;

typedef struct
{
    addon_cev_t  e[ADDON_CONN_Q];
    uint8_t      head;
    uint8_t      count;
    uint32_t     dropped;       /* notifications replaced or dropped        */
    addon_cgap_t gap[ADDON_CONN_SUBS];
    uint8_t      gap_next;      /* the place the next mark takes when all are used */
} addon_cq_t;

typedef enum
{
    ADDON_CQ_PUT = 0,           /* in a free place                          */
    ADDON_CQ_REPLACED,          /* a waiting NOTIFY of that characteristic: the latest wins */
    ADDON_CQ_MADE_ROOM,         /* the oldest NOTIFY was dropped for it     */
    ADDON_CQ_FULL,              /* no place and no NOTIFY to drop: the link must end */
} addon_cq_put_t;

void addon_cq_reset(addon_cq_t *q);
/** UP, DOWN, FAILED, READ, WRITTEN and SUBSCRIBED are never replaced. A NOTIFY
 *  with ev->stream is not replaced either (2026-12-31): it waits in order. A
 *  NOTIFY replaced or dropped marks its characteristic's gap; addon_cq_take
 *  reports it (out->gap) on the next NOTIFY of that characteristic and clears it. */
addon_cq_put_t addon_cq_put(addon_cq_t *q, const addon_cev_t *ev);
/** The same, knowing the subscriptions (2026-12-31): when the gap table is full, a mark of
 *  a characteristic that is not subscribed is the one to go. A stream subscription
 *  switched to plain with notifications waiting: the newest takes the oldest's place and
 *  the others go (each counted), so the order stays. */
addon_cq_put_t addon_cq_put_subs(addon_cq_t *q, const addon_cev_t *ev,
                                 const addon_csubs_t *subs);
/** Forgets every gap mark (the link ended), or one characteristic's (unsubscribed). */
void addon_cq_gap_clear(addon_cq_t *q);
void addon_cq_gap_forget(addon_cq_t *q, const uint8_t svc[16], const uint8_t chr[16]);
bool addon_cq_take(addon_cq_t *q, addon_cev_t *out);
bool addon_cq_pending(const addon_cq_t *q);

/* ---- the requests waiting for their event (pure) ------------------------------------- */

typedef enum
{
    ADDON_COP_READ = 1,
    ADDON_COP_WRITE,
    ADDON_COP_SUB,              /* the CCCD write of ble.subscribe           */
    ADDON_COP_UNSUB,            /* ... of ble.unsubscribe (no callback)      */
    ADDON_COP_DISC,             /* ble.services (2026-12-31)                 */
} addon_cop_kind_t;

typedef struct
{
    bool     used;
    uint8_t  kind;              /* addon_cop_kind_t                         */
    bool     has_fn;            /* a Berry callback waits for it            */
    uint32_t op;
    uint8_t  svc[16], chr[16];
} addon_cop_t;

typedef struct
{
    addon_cop_t e[ADDON_CONN_OPS];
} addon_cops_t;

void addon_cops_clear(addon_cops_t *t);
/** false when ADDON_CONN_OPS are waiting already. */
bool addon_cops_add(addon_cops_t *t, uint8_t kind, uint32_t op, bool has_fn,
                    const uint8_t svc[16], const uint8_t chr[16]);
/** The request of @p op, taken out of the table; false: none. */
bool addon_cops_take(addon_cops_t *t, uint32_t op, addon_cop_t *out);
/** True when @p op waits and is of @p kind; the table is not changed (2026-12-31). */
bool addon_cops_peek_kind(const addon_cops_t *t, uint32_t op, uint8_t kind);
/** The oldest waiting request, taken out (a link that ended); false: none. */
bool addon_cops_take_any(addon_cops_t *t, addon_cop_t *out);
size_t addon_cops_count(const addon_cops_t *t);
/** A request of @p kind waits (2026-12-31: one discovery at a time). */
bool addon_cops_has_kind(const addon_cops_t *t, uint8_t kind);

/* ---- the characteristics an add-on subscribed (pure) ---------------------------------- */

void addon_csubs_clear(addon_csubs_t *t);
/** Adds it (already there: no new place, @p existed true, and the stream flag
 *  is updated, 2026-12-31). false when ADDON_CONN_SUBS are held. */
bool addon_csubs_add(addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16],
                     bool stream, bool *existed);
/** True when the characteristic is subscribed in stream mode. */
bool addon_csubs_stream(const addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16]);
/** Sets the flag of an entry that is there (a refused re-subscribe puts the old one back). */
void addon_csubs_set_stream(addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16],
                            bool stream);
bool addon_csubs_has(const addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16]);
bool addon_csubs_remove(addon_csubs_t *t, const uint8_t svc[16], const uint8_t chr[16]);

/* ---- the address type a scan report had (pure) ------------------------------------------ */

typedef struct
{
    uint8_t addr[ADDON_CONN_HINTS][6];
    uint8_t type[ADDON_CONN_HINTS];
    uint8_t n;
    uint8_t next;               /* the oldest, once full                    */
} addon_chints_t;

void addon_chints_clear(addon_chints_t *h);
void addon_chints_put(addon_chints_t *h, const uint8_t addr[6], uint8_t type);
bool addon_chints_get(const addon_chints_t *h, const uint8_t addr[6], uint8_t *type);

/* ---- the options of ble.connect and the texts (pure) ------------------------------------ */

/** "aa:bb:cc:dd:ee:ff" (17 characters, any case) into @p addr, as printed
 *  (addr[0] is the first octet), with an optional " public" or " random"
 *  after it (2026-12-31, the value of a ble_device setting). @p atype (may be
 *  NULL) gets 0 public, 1 random, or -1 when the text says none. */
bool addon_conn_addr_parse(const char *text, uint8_t addr[6], int *atype);
/** "ble.connect: the address says <a> but addr_type says <b>" for an address
 *  that says @p addr_says (0 public, 1 random) against the other. */
void addon_conn_msg_atype_conflict(char *out, size_t n, uint8_t addr_says);
/** "public" (0) or "random" (1). */
bool addon_conn_atype_parse(const char *text, uint8_t *type);
/** timeout_ms within 1000..10000, else the sentence in @p err. */
bool addon_conn_timeout_ok(int64_t v, char *err, size_t n);
void addon_conn_msg_addr(char *out, size_t n);
void addon_conn_msg_atype(char *out, size_t n);
void addon_conn_msg_uuid(char *out, size_t n, const char *call);
/** ble.subscribe's options (2026-12-31): true when @p key is one it knows
 *  ("stream"), else the sentence in @p err. */
bool addon_conn_sub_opt_key_ok(const char *key, char *err, size_t n);
/** "ble.<call>: <key> must be <what>" for a wrong kind of an option. */
void addon_conn_msg_opt_type(char *out, size_t n, const char *call, const char *key,
                             addon_bo_kind_t kind);
/** "ble.connect refused: <why>" into @p out. */
int addon_conn_refused_text(char *out, size_t n, const char *why);
/** "ble.<call>: not connected". */
int addon_conn_notconn_text(char *out, size_t n, const char *call);
/** "ble.<call> refused: <why>". */
int addon_conn_call_refused_text(char *out, size_t n, const char *call, const char *why);
/** The key of an op's callback in the Berry map: "op:<n>". */
void addon_conn_op_key(char *out, size_t n, uint32_t op);
/** The key of a subscription's callback: "sub:" and 64 hex digits. */
void addon_conn_sub_key(char *out, size_t n, const uint8_t svc[16], const uint8_t chr[16]);

/* the manifest (addon_manifest_ble.c) */
addon_ble_conn_t addon_manifest_ble_conn(const addon_manifest_t *m);
uint16_t addon_manifest_ble_lease_s(const addon_manifest_t *m);
uint32_t addon_manifest_ble_every_s(const addon_manifest_t *m);

/* GET /api/addons: the ble object's connection fields, `,"connected":..` and so on
   (addon_http_json.c); the object's brace is the caller's */
void addon_json_ble_conn_fields(addon_out_t *o, bool connected, uint32_t connects,
                                uint32_t fails, uint32_t notifies_dropped);

/* ---- the device side (addon_ble_conn.c, addon_bind_ble_conn.c) --------------------------- */

typedef struct
{
    uint8_t  addr[6];
    uint8_t  addr_type;
    uint16_t timeout_ms;
} addon_conn_req_t;

/** NULL when the connect began (its callback comes on addon_run), else the
 *  sentence of why not (the gate's, ble_manager's, "no memory for the
 *  connection"). */
const char *addon_ble_conn_start(addon_slot_t *s, const addon_conn_req_t *r);

/** A request on this add-on's link. NULL: queued (@p op is its id), else the
 *  sentence. "not connected" when no link is up. */
const char *addon_ble_conn_read(addon_slot_t *s, const addon_uuid_t *svc,
                                const addon_uuid_t *chr, bool has_fn, uint32_t *op);
const char *addon_ble_conn_write(addon_slot_t *s, const addon_uuid_t *svc,
                                 const addon_uuid_t *chr, const uint8_t *d, size_t n,
                                 bool response, bool has_fn, uint32_t *op);
const char *addon_ble_conn_subscribe(addon_slot_t *s, const addon_uuid_t *svc,
                                     const addon_uuid_t *chr, bool on, bool stream,
                                     uint32_t *op);

/** ble.services (2026-12-31): queues a discovery of everything the device offers
 *  (one DISCOVERED event answers). NULL: queued (@p op is its id), else the
 *  sentence: ADDON_CONN_DISC_BUSY when one runs already. */
const char *addon_ble_conn_discover(addon_slot_t *s, uint32_t *op);

#define ADDON_CONN_NOT_CONNECTED "not connected"
#define ADDON_CONN_DISC_BUSY     "a discovery is running already"

/** ble.disconnect(): true when a link was open or being made. */
bool addon_ble_conn_disconnect(addon_slot_t *s);
bool addon_ble_conn_up(uint8_t slot);               /* ble.connected()       */
unsigned addon_ble_conn_links(uint8_t slot);        /* ble.state().connected_devices */

/** @p s stops, crashes or goes: its link ends (ble_manager's barrier), its
 *  queue is freed, nothing is called (before its VM is deleted). */
void addon_ble_conn_stopped(addon_slot_t *s);

/** The address type of the last scan report of @p addr delivered to @p slot,
 *  else public (0). */
uint8_t addon_ble_conn_type_hint(uint8_t slot, const uint8_t addr[6]);
void addon_ble_conn_note_report(uint8_t slot, const uint8_t addr[6], uint8_t type);

/** addon_run's side: the events and the lease, with the time of the next work. */
bool addon_ble_conn_waiting(void);
bool addon_ble_conn_due(int64_t *due_ms);
void addon_ble_conn_run(bool (*stop_waits)(void));

/** For GET /api/addons. */
void addon_ble_conn_info(uint8_t slot, bool *connected, uint32_t *connects,
                         uint32_t *fails, uint32_t *notifies_dropped);

/* ---- the Berry side (addon_bind_ble_conn.c) --------------------------------------------- */

extern const char ADDON_CONN_MAP[];     /* "disc": the on_disconnect handler  */
extern const char ADDON_CONN_FNS[];     /* "connect", "op:<n>", "sub:<..>": the link's callbacks,
                                           a new map at the end of each link  */

typedef enum
{
    ADDON_CC_CONNECT_OK,        /* fn(true, {mtu})                          */
    ADDON_CC_CONNECT_FAIL,      /* fn(false, {reason}); the link's callbacks are forgotten */
    ADDON_CC_DISC,              /* on_disconnect(reason); the link's callbacks are forgotten */
    ADDON_CC_READ,              /* fn(data, nil) or fn(nil, err); single use */
    ADDON_CC_WRITE,             /* fn(ok, err); single use                  */
    ADDON_CC_NOTIFY,            /* fn(data, gap) (gap: 2026-12-31)          */
    ADDON_CC_DISCOVERED,        /* fn(list, nil, more) or fn(nil, err); single use (2026-12-31) */
    ADDON_CC_FORGET,            /* only the key is taken out of the map     */
} addon_cc_kind_t;

typedef struct
{
    addon_cc_kind_t kind;
    const char     *key;        /* "connect", "op:3", "sub:..." (unused for DISC) */
    const char     *text;       /* the reason or the error word             */
    const uint8_t  *data;
    size_t          len;
    uint16_t        mtu;
    bool            ok;
    bool            gap;                /* NOTIFY: a value was lost before this one */
    const addon_disc_entry_t *disc;     /* DISCOVERED: @c len entries           */
    bool            more;               /* DISCOVERED: the list was cut         */
} addon_conn_call_t;

/** Runs the Berry callback of @p c on addon_run under the add-on's deadline
 *  (an addon_vm_call); the reason it ended (NONE: fine). A callback that
 *  raises is counted and logged, the add-on goes on. */
addon_reason_t addon_ble_conn_deliver(addon_slot_t *s, const addon_conn_call_t *c);
/** The calls and the two maps are added to the `ble` module on the stack. */
void addon_bind_ble_conn_add(struct bvm *vm);
