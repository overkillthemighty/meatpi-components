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
 * @file ble_manager_central_private.h
 * @brief The central (2026-12-30), internal: the pure half
 *        (ble_manager_central_core.c, host-tested: the refusals and their
 *        sentences, status words, the request queue, the discovery cache and
 *        the plan of what a request needs next), the link table's types and
 *        the calls between ble_manager_central.c (links, GAP events, the
 *        public API) and ble_manager_central_gatt.c (the requests, run on the
 *        host task). No NimBLE types: the host test compiles the pure half.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "ble_manager.h"

struct ble_gap_event;   /* NimBLE; opaque here so the host build compiles */

#ifdef __cplusplus
extern "C" {
#endif

#define BLM_CEN_Q_MAX          4        /* requests waiting per link               */
#define BLM_CEN_SVC_MAX        4        /* services cached per link                */
#define BLM_CEN_CHR_MAX        16       /* characteristics cached per service      */
#define BLM_CEN_VAL_MAX        512      /* the longest value read or written       */
#define BLM_CEN_TIMEOUT_MIN_MS 1000u
#define BLM_CEN_TIMEOUT_MAX_MS 10000u
#define BLM_CEN_MTU_MIN        23u
#define BLM_CEN_MTU_MAX        247u
#define BLM_CEN_REASON_LOCAL   0x16u    /* HCI: terminated by the local host       */
#define BLM_CEN_ATT_OVERHEAD   3u       /* opcode + handle in a write              */
#define BLM_CEN_PROP_NOTIFY    0x10u
#define BLM_CEN_PROP_INDICATE  0x20u
#define BLM_CEN_CCCD_UUID      0x2902u

/* ---- the refusals (pure) ------------------------------------------------------ */

typedef enum
{
    BLM_CEN_OK = 0,
    BLM_CEN_E_OWNER,        /* no owner name, or too long                     */
    BLM_CEN_E_PEER,         /* no address                                     */
    BLM_CEN_E_ATYPE,        /* address type other than public or random       */
    BLM_CEN_E_TIMEOUT,      /* timeout_ms out of 1000..10000                  */
    BLM_CEN_E_MTU,          /* mtu out of 23..247                             */
    BLM_CEN_E_OFF,          /* Bluetooth off, stopping or not synced          */
    BLM_CEN_E_PROFILE,      /* the lean memory profile: no room for a link    */
    BLM_CEN_E_SAME,         /* a link to that address exists                  */
    BLM_CEN_E_FULL,         /* BLE_MANAGER_CENTRAL_MAX links are held         */
    BLM_CEN_E_BUSY,         /* a connect is in progress                       */
    BLM_CEN_E_NO_ROOM,      /* the controller has no room                     */
    BLM_CEN_E_LINK,         /* no such link                                   */
    BLM_CEN_E_NOT_UP,       /* the link is not up (yet, or any more)          */
    BLM_CEN_E_UUID,         /* a request without its uuids                    */
    BLM_CEN_E_CB,           /* a connect without a callback or a link out     */
    BLM_CEN_E_QUEUE,        /* BLM_CEN_Q_MAX requests wait already            */
    BLM_CEN_E_WLEN,         /* a write of more than 512 bytes, or no data     */
    BLM_CEN_E_NRLEN,        /* more than MTU-3 bytes without response         */
    BLM_CEN_E_OTHER,        /* any other host error (the sentence names it)   */
} blm_cen_verdict_t;

typedef struct
{
    const char *owner;
    const ble_manager_peer_t *peer;
    bool have_cb;           /* a callback and somewhere to put the link number */
    uint16_t timeout_ms;
    uint16_t mtu;
    bool ready;             /* running, host in sync, not stopping            */
    uint8_t max_act;        /* the applied profile's controller activities    */
    size_t held;            /* links in use (a connect in progress counts)    */
    bool connecting;        /* a connect is in progress                       */
    bool same_addr;         /* a link to peer->addr exists                    */
} blm_cen_req_t;

/** Judge a connect, in this order: owner, callback, address,
 *  address type, timeout, mtu, Bluetooth off, lean profile, same device,
 *  links held, connect in progress. */
blm_cen_verdict_t blm_cen_check_connect(const blm_cen_req_t *r);

typedef enum
{
    BLM_OP_READ = 1,
    BLM_OP_WRITE,
    BLM_OP_SUBSCRIBE,
    BLM_OP_DISCOVER,        /* 2026-12-31: no uuids                           */
} blm_op_kind_t;

typedef struct
{
    bool link_open;         /* the link number names a link                   */
    bool up;                /* ... which is up and not ending                 */
    bool uuids;             /* service and characteristic given               */
    size_t queued;          /* requests waiting on it now                     */
    blm_op_kind_t kind;
    size_t n;               /* write: bytes                                   */
    bool data_given;        /* write: data pointer (n > 0)                    */
    bool response;          /* write: with response                           */
    uint16_t mtu;           /* the link's MTU                                 */
} blm_cen_opreq_t;

blm_cen_verdict_t blm_cen_check_op(const blm_cen_opreq_t *r);
/** The sentence of a verdict (a constant); "" for OK and OTHER. */
const char *blm_cen_sentence(blm_cen_verdict_t v);
/** The sentence of BLM_CEN_E_OTHER with the NimBLE error @p rc. */
void blm_cen_other_sentence(int rc, char *out, size_t cap);
esp_err_t blm_cen_esp_err(blm_cen_verdict_t v);

/* ---- status words and NimBLE's numbers (pure; the numbers are checked
   against the headers where the target compiles them) ---------------------- */

#define BLM_HS_ENOMEM        6
#define BLM_HS_ENOTCONN      7
#define BLM_HS_ETIMEOUT      13
#define BLM_HS_EDONE         14
#define BLM_HS_ATT_BASE      0x100      /* + the ATT error code                */
#define BLM_HS_HCI_BASE      0x200      /* + the HCI error code                */
#define BLM_HCI_MEM_CAPACITY 0x07u
#define BLM_HCI_CONN_LIMIT   0x09u

/** NimBLE's result of a GATT procedure as an event status (0 = ok). */
int blm_cen_status_of_hs(int rc);
/** The status of a failed connect (a BLE_GAP_EVENT_CONNECT status). */
int blm_cen_connect_status(int rc);
/** The HCI reason a NimBLE code carries (0x200 + reason), else @p dflt. */
uint8_t blm_cen_hci_reason(int rc, uint8_t dflt);
/** The words of an event status; "" for 0. */
const char *blm_cen_status_text(int status);
/** The CCCD value for @p on: 1 notify, 2 indicate (only when the properties
 *  lack notify), 0 for off. @p ok is false when on is asked of a
 *  characteristic that has neither. */
uint8_t blm_cen_cccd_value(uint8_t props, bool on, bool *ok);

/** A UUID of 2, 4 or 16 raw bytes (air order) as 16 bytes on the Bluetooth
 *  base; false for another size. */
bool blm_cen_uuid_expand(const uint8_t *raw, size_t n, uint8_t out[16]);
/** Whether @p u is a 16 bit UUID on the base; @p v gets it. */
bool blm_cen_uuid16(const uint8_t u[16], uint16_t *v);

/* ---- the request queue (pure): 4 per link, one runs at a time ------------------ */

typedef struct
{
    blm_op_kind_t kind;
    uint32_t op;
    uint8_t svc[16], chr[16];
    bool response;          /* write                                          */
    bool on;                /* subscribe                                      */
    uint16_t len;           /* write                                          */
} blm_cen_op_t;

typedef struct
{
    blm_cen_op_t e[BLM_CEN_Q_MAX];
    uint8_t data[BLM_CEN_Q_MAX][BLM_CEN_VAL_MAX];
    uint8_t head;
    uint8_t count;
} blm_cen_q_t;

void blm_cq_clear(blm_cen_q_t *q);
/** Appends a copy of @p h with @p d (h->len bytes); false when full. */
bool blm_cq_push(blm_cen_q_t *q, const blm_cen_op_t *h, const uint8_t *d);
/** The oldest request, NULL when empty (its data: blm_cq_head_data). */
const blm_cen_op_t *blm_cq_head(const blm_cen_q_t *q);
const uint8_t *blm_cq_head_data(const blm_cen_q_t *q);
void blm_cq_pop(blm_cen_q_t *q);
size_t blm_cq_count(const blm_cen_q_t *q);
/** @p owner is the owner of a link (@p link_owner): both given and equal. */
bool blm_cen_owner_matches(const char *link_owner, const char *owner);
/** The request that failed with @p status found the link broken or timed out
 *  (the host ends the link after its procedure timeout): no next request. */
bool blm_cen_status_ends_link(int status);
/** The next op id: never 0. */
uint32_t blm_cen_next_op(uint32_t *counter);

/* ---- the discovery cache (pure): 4 services of 16 characteristics per link ------- */

typedef struct
{
    uint8_t uuid[16];
    uint16_t def, val;
    uint8_t props;
    uint16_t cccd;          /* 0 = not found (yet)                             */
    bool dsc_done;          /* descriptors were asked                          */
} blm_dc_chr_t;

typedef struct
{
    uint8_t uuid[16];
    uint16_t start, end;
    uint8_t nchr;
    bool chrs_done;         /* the characteristics were asked                  */
    blm_dc_chr_t chr[BLM_CEN_CHR_MAX];
} blm_dc_svc_t;

typedef struct
{
    uint8_t nsvc;
    blm_dc_svc_t svc[BLM_CEN_SVC_MAX];
} blm_dc_t;

void blm_dc_clear(blm_dc_t *dc);
int  blm_dc_add_svc(blm_dc_t *dc, const uint8_t uuid[16], uint16_t start, uint16_t end);
/** false when the service holds 16 already (the rest are not kept). */
bool blm_dc_add_chr(blm_dc_svc_t *s, const uint8_t uuid[16], uint16_t def,
                    uint16_t val, uint8_t props);
int  blm_dc_find_svc(const blm_dc_t *dc, const uint8_t uuid[16]);
int  blm_dc_find_chr(const blm_dc_svc_t *s, const uint8_t uuid[16]);
/** The characteristic whose value handle is @p handle. */
bool blm_dc_find_handle(const blm_dc_t *dc, uint16_t handle, int *svc, int *chr);

typedef enum
{
    BLM_PLAN_FAIL,          /* the request ends with status                    */
    BLM_PLAN_DISC_SVC,      /* find the service                                */
    BLM_PLAN_DISC_CHR,      /* find its characteristics (start..end)           */
    BLM_PLAN_DISC_DSC,      /* find the CCCD (start..end)                      */
    BLM_PLAN_IO,            /* do it on handle                                 */
} blm_plan_kind_t;

typedef struct
{
    blm_plan_kind_t kind;
    int status;             /* FAIL                                            */
    uint8_t svc, chr;       /* cache indexes                                   */
    uint16_t handle;        /* IO: the value handle, or the CCCD's             */
    uint16_t start, end;    /* DISC_CHR, DISC_DSC                              */
    uint8_t cccd_value;     /* IO of a subscribe                               */
} blm_plan_t;

/** What @p op needs next given what is cached. Called again after each
 *  discovery step until it says IO or FAIL. */
void blm_cen_plan(const blm_dc_t *dc, const blm_cen_op_t *op, blm_plan_t *out);

/* ---- the collector of a discovery (2026-12-31, pure): services first (24),
   then each one's characteristics; one list of 128 entries ----------------- */

typedef struct
{
    uint8_t uuid[16];
    uint16_t start, end;
} blm_disc_svc_t;

typedef struct
{
    ble_manager_disc_entry_t e[BLE_MANAGER_DISC_MAX_ENTRIES];
    blm_disc_svc_t svc[BLE_MANAGER_DISC_MAX_SVC];
    uint16_t n;             /* entries                                         */
    uint8_t nsvc;           /* services found                                  */
    bool more;              /* something was cut                               */
} blm_disc_t;

void blm_disc_clear(blm_disc_t *d);
/** A service found: false (and more) when 24 are held; it is not kept. */
bool blm_disc_add_svc(blm_disc_t *d, const uint8_t uuid[16], uint16_t start, uint16_t end);
/** Appends the entry of service @p i (< nsvc); false (and more) when full. */
bool blm_disc_open_svc(blm_disc_t *d, uint8_t i);
/** Appends a characteristic of the open service; false (and more) when full. */
bool blm_disc_add_chr(blm_disc_t *d, const uint8_t uuid[16], uint8_t props, uint16_t val);

/* ---- the pause of the scan for a connect (pure decisions; ble_manager_scan_
   restart.c does them) -------------------------------------------------------- */

typedef enum
{
    BLM_PAUSE_NOTHING,      /* no scan runs: only block new starts             */
    BLM_PAUSE_CANCEL,       /* stop the controller's scan, keep the owner's    */
} blm_pause_act_t;

typedef enum
{
    BLM_RESUME_NOTHING,
    BLM_RESUME_RESTART,     /* start the controller's scan again               */
} blm_resume_act_t;

blm_pause_act_t  blm_scan_pause_act(bool scan_on, bool already_paused);
blm_resume_act_t blm_scan_resume_act(bool was_paused, bool scan_on);
/** A restart or a start may reach the controller (not while paused). */
bool blm_scan_may_run(bool paused);

typedef enum
{
    BLM_START_NOW,          /* ble_gap_disc() now                              */
    BLM_START_DEFERRED,     /* taken, held; blm_scan_resume() starts it (2026-12-30) */
} blm_start_act_t;

/** A start that passed its checks: made now, or held until the connect's
 *  pause ends (not refused: its owner keeps its subscribers). */
blm_start_act_t blm_scan_start_act(bool paused);

/* ---- the MTU exchange's timeout (2026-12-30, pure) ------------------------------- */

#define BLM_CEN_MTU_TIMEOUT_MS  3000u   /* after the connect event                 */

typedef enum
{
    BLM_MTU_NOTHING,        /* it ended, or the link is going: nothing to do  */
    BLM_MTU_FAIL,           /* end the link: FAILED "timeout" (no UP with an
                               exchange outstanding)                          */
} blm_mtu_act_t;

/** The timer fired: @p waiting is the link still waiting for the exchange
 *  (state MTU), @p ending an end was asked. */
blm_mtu_act_t blm_cen_mtu_timeout_act(bool waiting, bool ending);
/** A result of the exchange (the callback, or the host's MTU event) counts:
 *  not after the timeout ended the link (@p timed_out). */
bool blm_cen_mtu_result_ok(bool timed_out);
/** An error status in the MTU exchange callback that says the link is lost
 *  (BLE_HS_ENOTCONN, BLE_HS_ETIMEOUT): no UP then, the disconnect event
 *  follows and counts a failed connect (2026-12-30). Any other error: the peer
 *  refused the exchange, the link goes up with the MTU it has. */
bool blm_cen_mtu_err_is_link_loss(int status);

/* ---- the bond store never keeps anything of a central link (pure) ---------------- */

typedef enum
{
    BLM_STORE_PASS,         /* the host's own rule applies                    */
    BLM_STORE_REFUSE,       /* refused: nothing is written, nothing evicted   */
} blm_store_act_t;

/** A write of a record about a peer (our keys, its keys, a CCCD, supported
 *  features): refused when the peer is one of a central link's and is not
 *  bonded already (@p peer_based: the record is such a kind; a bond that
 *  exists, a phone's too, is left as it is). */
blm_store_act_t blm_cen_store_write_act(bool peer_based, bool peer_is_central,
                                        bool already_bonded);
/** The store is full while a central link pairs: never evict a phone's bond. */
blm_store_act_t blm_cen_store_full_act(bool conn_is_central);
/** NimBLE host calls (ble_manager_host_nimble.c's on_sync): puts the guard on
 *  the store's callbacks again (the host sets them at every start). */
void blm_central_store_guard(void);

/* ---- the callbacks in flight and the host-task call (2026-12-30, pure) -------------- */

#define BLM_CBT_MAX 8           /* owners at once: more than the links can have */

typedef struct
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    unsigned n;
} blm_cbt_ent_t;

typedef struct
{
    blm_cbt_ent_t e[BLM_CBT_MAX];
} blm_cbt_t;

/** Callbacks in flight, counted by their owner's name (not by the slot that
 *  made them: a slot is reused at once). All under the caller's lock. */
void blm_cbt_init(blm_cbt_t *t);
bool blm_cbt_enter(blm_cbt_t *t, const char *owner);
void blm_cbt_leave(blm_cbt_t *t, const char *owner);
unsigned blm_cbt_busy(const blm_cbt_t *t, const char *owner);   /* NULL: all */

typedef enum
{
    BLM_RPC_IDLE,
    BLM_RPC_QUEUED,         /* put on the host's queue                          */
    BLM_RPC_RUNNING,        /* the host task took it                            */
    BLM_RPC_DONE,
    BLM_RPC_TAKEN,          /* taken back by the caller before it started       */
} blm_rpc_state_t;

typedef struct
{
    int state;
} blm_rpc_t;

void blm_rpc_arm(blm_rpc_t *r);                 /* a call is queued             */
bool blm_rpc_start(blm_rpc_t *r);               /* host task: false = taken back */
void blm_rpc_finish(blm_rpc_t *r);
bool blm_rpc_take_back(blm_rpc_t *r);           /* caller: true = it never runs  */
blm_rpc_state_t blm_rpc_state(const blm_rpc_t *r);

/* ---- the link table (ble_manager_central.c) and its requests
   (ble_manager_central_gatt.c) ------------------------------------------------- */

typedef enum
{
    BLM_CL_FREE = 0,
    BLM_CL_CONNECTING,      /* ble_gap_connect() is out                        */
    BLM_CL_MTU,             /* connected, the MTU exchange runs                */
    BLM_CL_UP,
} blm_cl_state_t;

typedef struct blm_cen_link
{
    uint8_t state;          /* blm_cl_state_t                                  */
    bool ending;            /* an end was asked: no new requests               */
    bool cancelled;         /* the owner cancelled the connect                 */
    uint8_t gen;            /* a new one per use: a late callback is ignored   */
    uint8_t cause;          /* the status DOWN carries (0, PAIRING, BT_OFF)    */
    uint8_t idx;            /* 0-based                                         */
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    ble_manager_cev_cb_t cb;
    void *ctx;
    ble_manager_peer_t peer;
    uint16_t conn;          /* the host's connection handle                    */
    uint16_t mtu;
    bool mtu_late;          /* UP went out with the default: a late MTU result is ignored */
    uint32_t up_ms;
    uint32_t notify_dropped;    /* notifications of an unknown handle          */
    /* the requests: the host task only */
    bool busy;              /* a request is out in the host                    */
    uint8_t phase;
    uint8_t cur_svc;        /* discovery: the next service to ask             */
    uint8_t cur_chr;
    uint16_t tmp_start, tmp_end;
    bool tmp_found;
    uint16_t rd_len;
    blm_cen_q_t q;
    blm_dc_t dc;
    uint8_t rd[BLM_CEN_VAL_MAX];
} blm_cen_link_t;

/** The state of the table is guarded by one short critical section: no host
 *  call, no callback and no log inside. */
void blm_cen_lock(void);
void blm_cen_unlock(void);
blm_cen_link_t *blm_cen_link_at(uint8_t idx);
uintptr_t blm_cen_token(const blm_cen_link_t *l);
/** The link of a callback's token; NULL when it ended since. */
blm_cen_link_t *blm_cen_link_of(uintptr_t token);
/** Delivers @p ev (the link number filled in) unless the owner is gone. */
void blm_cen_emit(blm_cen_link_t *l, ble_manager_cev_t *ev);

/** Between ble_manager_central*.c (the files' own section of the table's calls). */
void blm_cen_emit_free(blm_cen_link_t *l, ble_manager_cev_t *ev);  /* the last event: slot free */
uint32_t blm_cen_now_ms(void);
void blm_cen_addr_text(const blm_cen_link_t *l, char *out, size_t cap);  /* aa:bb.. */
int blm_cen_end_link(blm_cen_link_t *l);        /* the host's rc; the event that follows frees */
/** Callbacks in flight of @p owner's links (NULL: all). */
unsigned blm_cen_cb_busy(const char *owner);
typedef enum
{
    BLM_RUN_DONE,           /* it ran, to its end                              */
    BLM_RUN_NEVER,          /* the host task does not serve the call (stack down,
                               no mutex yet, argument too big): nothing else
                               runs the work                                   */
    BLM_RUN_BUSY,           /* it did not run (2026-12-30): the mutex was not got
                               in time (an earlier call holds it and may still
                               be in the host task), or the call was taken back
                               unstarted while the host task runs on           */
    BLM_RUN_WEDGED,         /* it started and has not ended: do not run it
                               again from another task                         */
} blm_run_t;

/** Runs @p fn(arg) on the host task and waits for it up to @p wait_ms (on the
 *  host task: in line); a call that started is waited for 5 s more. The
 *  caller of a NEVER may do the work itself (the host task does not serve the
 *  call, so nothing else runs it); after a BUSY or a WEDGED never: the host
 *  task may be in that very work. */
blm_run_t blm_cen_on_host(void (*fn)(void *), const void *arg, size_t n, uint32_t wait_ms);

/* ---- the forced end's decisions (2026-12-30, pure, host-tested) ------------------ */

typedef struct
{
    uint8_t kind;           /* ble_manager_cev_kind_t                          */
    int status;
} blm_force_ev_t;

/** The event a forced end of a link in @p state gives: DOWN only for UP, FAILED
 *  for CONNECTING and MTU (no UP was delivered). The status is the link's
 *  @p cause when set, else @p status; a FAILED that would carry 0 says
 *  "disconnected". */
blm_force_ev_t blm_cen_force_event(uint8_t state, uint8_t cause, int status);
/** A forced end that names a link by its token (@p by_gen) matches a slot only
 *  while its generation is still @p want. */
bool blm_cen_force_gen_ok(bool by_gen, uint8_t want, uint8_t have);

typedef enum
{
    BLM_FORCE_DONE,         /* it ran, or is stuck (logged): nothing more      */
    BLM_FORCE_RETRY,        /* the host task was busy: wait and try again      */
    BLM_FORCE_INLINE,       /* the host task does not run: do it here          */
    BLM_FORCE_GIVE_UP,      /* still busy after the last try: touch no link    */
} blm_force_act_t;

#define BLM_FORCE_TRIES 3

/** What to do after attempt number @p tries (1-based) answered @p r. */
blm_force_act_t blm_cen_force_act(blm_run_t r, unsigned tries);

/** The links' MTU timers (gap.c): one is only stopped (a forced end, any
 *  task: its event may be queued, so it is never deinitialised there), all of
 *  them are deinitialised in blm_central_host_stopped() (nimble_port_deinit()
 *  frees the pool the callouts live in). They start again on next use. */
void blm_cen_mtu_timer_stop(uint8_t idx);
void blm_cen_mtu_timers_down(void);
/** Ends one link by force on the host task (its end failed); @p token is the
 *  link's (blm_cen_token): a slot that was reused since is left alone. */
void blm_cen_force_link(uintptr_t token, uint8_t status);
void blm_cen_kick(void);                        /* a request was queued: the host task runs it */
void blm_cen_events_down(void);                 /* deinit kick/RPC events (host parked) */
void blm_cen_kick_enable(bool on);              /* the host's queue takes kicks (stack up) */
void blm_cen_set_stopping(bool on);             /* connects are refused: the stack goes down */
int blm_cen_gap_event(struct ble_gap_event *event, void *arg);  /* the links' GAP callback */

/** Host task: a notification of @p handle on @p l (the mbuf is the host's). */
struct os_mbuf;
void blm_cen_gatt_notify(blm_cen_link_t *l, uint16_t handle, struct os_mbuf *om);

/** The host task: runs what every link's queue holds. */
void blm_cen_gatt_pump(void);
void blm_cen_gatt_run(blm_cen_link_t *l);
/** Every request of @p l ends with @p status (current one and the queue). */
void blm_cen_gatt_fail_all(blm_cen_link_t *l, int status);

/* ---- hooks for the rest of ble_manager (stubs without NimBLE) --------------------- */

typedef struct
{
    uint8_t link;
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    uint8_t addr_type;
    uint16_t mtu;
    uint32_t up_s;
    uint32_t notify_dropped;
} blm_central_info_t;

void blm_central_stack_up(void);        /* with the stack's bring-up               */
void blm_central_stack_down(void);      /* before the host stops: ends every link  */
void blm_central_host_reset(void);      /* host task: every link is gone           */
/** After nimble_port_stop() and the host task's park, before
 *  nimble_port_deinit(): the links left are freed here (nothing runs beside
 *  it) and the callouts deinitialised, once. */
void blm_central_host_stopped(void);
/** The links in use, @p out up to @p max; returns how many. */
size_t blm_central_snapshot(blm_central_info_t *out, size_t max);

#ifdef __cplusplus
}
#endif
