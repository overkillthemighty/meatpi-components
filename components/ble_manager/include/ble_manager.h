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
 * @file ble_manager.h
 * @brief WiCAN BLE GATT server owner (feature component).
 *
 * Rewrite of the legacy `ble.c` against the Coding Standard, preserving the
 * ON-AIR CONTRACT exactly, same services, characteristic UUIDs, security
 * model and device name, so every existing app/tool keeps working:
 *
 *  - Device Information Service (0x180A): manufacturer "MEATPI.COM", model
 *    "WiCAN-PRO", serial (derived from the device name), HW/FW/SW revision,
 *    system id, regulatory certification: all read-only.
 *  - FFF0 service (advertised): FFF1 notify/indicate = data OUT, FFF2
 *    write/write-NR = data IN (the ELM/OBD data pipe), plus the two 128-bit
 *    COMMAND-LINE characteristics (CLI OUT notify + CLI IN write with
 *    long-write support) kept for the future cmdline_manager.
 *  - Security: LE Secure Connections + MITM + bonding, static passkey
 *    (settings), IO_CAP_OUT, 16-byte keys, ENC_MITM permissions on every
 *    data characteristic, local privacy (RPA), MTU 517, runtime pairing
 *    enable/disable.
 *  - Device name: "WiC_<device id>", the id comes from
 *    dev_status_manager_device_id() (12 hex chars of the SoftAP MAC).
 *
 * Data-path face: the standard endpoint trio (subscribe/unsubscribe/send,
 * chunk layout shared with obd_chip/socket_manager), glue or main wraps it
 * into a bridge_manager endpoint, so OBD↔BLE / CAN↔BLE / anything↔BLE are
 * configured bridges, not code here. ONE subscriber (a BLE link is one
 * bridge endpoint).
 *
 * Coexistence note: the legacy code stopped WiFi/config server on BLE
 * connect (sideways calls). This component only publishes
 * DEV_STATUS_BIT_BLE_ENABLED/CONNECTED: any radio-coexistence policy
 * belongs to the composition root, not here (Architecture §2).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"

#ifdef __cplusplus
extern "C" {
#endif

/* Chunk layout shared with the firmware-wide endpoint convention. */
#define BLE_MANAGER_CHUNK_SIZE 128

typedef struct
{
    uint16_t len;
    uint8_t  data[BLE_MANAGER_CHUNK_SIZE];
} ble_chunk_t;

/** Register settings ("ble_manager") + log descriptors. No radio traffic. */
esp_err_t ble_manager_init(void);

/** Bring the BLE stack up per the boot-applied settings (controller +
 *  Bluedroid + GATT tables + advertising). `enabled=false` = ESP_OK with the
 *  radio left off. ESP_ERR_INVALID_STATE if unconfigured (§4.3 step 5). */
esp_err_t ble_manager_start(void);

/** Stop advertising and shut the BLE stack down. */
esp_err_t ble_manager_stop(void);

/* ---- endpoint trio (the bridge ABI, same shape as obd_chip/sockets) ------ */

/** Attach the ONE subscriber queue (items ble_chunk_t): FFF2 writes from the
 *  client flow into it. ESP_ERR_INVALID_STATE if taken. */
esp_err_t ble_manager_subscribe(QueueHandle_t q);
esp_err_t ble_manager_unsubscribe(QueueHandle_t q);

/** TX to the client as FFF1 notifications, queued, packed to the
 *  negotiated MTU by the TX task (legacy packing/congestion logic).
 *  ESP_ERR_INVALID_STATE when no client is connected. */
esp_err_t ble_manager_send(const uint8_t *data, size_t len);

/* ---- status ----------------------------------------------------------------- */

/** True when BLE is enabled in SETTINGS: the configured truth, stable
 *  across runtime stop/start cycles (interface_manager's policy input;
 *  the BLE_ENABLED dev-status bit tracks the RUNNING state instead). */
bool ble_manager_is_enabled(void);
bool ble_manager_is_connected(void);
bool ble_manager_is_secured(void);   /* authenticated + encrypted pairing */

/* ---- the pairing window (2026-12-05; README "The pairing window") ---------
 * A new phone pairs only while pairing is open: for the minutes of the
 * setting `pairing_window_min` after Bluetooth was switched on, after a new
 * passkey, and after the owner asked (the page, the device's button). One
 * phone an opening: a pairing that succeeds closes it. A phone that is
 * paired connects at any time. With the setting at 0 an opening has no end
 * (the behaviour before the window). Nothing of it is stored: a restart
 * closes an opening. */

/** Who asked for pairing to be opened (the security log names it). */
typedef enum
{
    BLE_MANAGER_PAIRING_BY_DEVICE = 0, /**< the firmware itself               */
    BLE_MANAGER_PAIRING_BY_PAGE,       /**< the web interface or the HTTP API */
    BLE_MANAGER_PAIRING_BY_CONSOLE,
    BLE_MANAGER_PAIRING_BY_BUTTON,     /**< the device's button               */
} ble_manager_pairing_by_t;

/** Opens pairing; an opening that is on starts its time again. @p who: the
 *  asker's address for the security log, NULL without one. @p left_s (may
 *  be NULL) gets the seconds it lasts, 0 = no end.
 *  ESP_ERR_INVALID_STATE while Bluetooth does not run. */
esp_err_t ble_manager_pairing_open(ble_manager_pairing_by_t by, const char *who,
                                   uint32_t *left_s);
/** ble_manager_pairing_open() by the firmware itself, for a caller that
 *  has nothing to tell and nothing to learn. */
void ble_manager_pairing_enable(void);
/** Closes pairing (a pairing that is under way goes on). */
void ble_manager_pairing_disable(void);
/** Pairing is open now. */
bool ble_manager_pairing_is_enabled(void);
/** Seconds the opening still lasts; 0 = closed, or open without an end
 *  (ble_manager_pairing_is_enabled() tells the two apart). */
uint32_t ble_manager_pairing_left_s(void);

/** The ONE listener for an opening that has an end: @p open = it began, or
 *  it is over (its time, a pairing, a caller). The composition root shows
 *  it on the LED. Called from the task that opened or closed pairing, from
 *  the Bluetooth host task (a pairing) and from esp_timer's task (the
 *  time): short, no long wait. Set before ble_manager_start(); NULL takes
 *  it away. */
typedef void (*ble_manager_pairing_cb_t)(bool open);
esp_err_t ble_manager_set_pairing_cb(ble_manager_pairing_cb_t cb);

/** The passkey of this boot is the factory one (123456), or the settings
 *  were not applied. Bluetooth cannot be switched on with it since
 *  2026-12-04; a device set up before that keeps running with it, and a
 *  link paired with it is not the owner's for certain: ble_http does not
 *  let its requests count as a login. */
bool ble_manager_passkey_is_factory(void);

/* ---- command line characteristics (future cmdline_manager registers) -------- */

/** Handler for complete CLI lines written to CLI IN (secured links only).
 *  Runs in the BT stack callback: keep it short or hand off to a task. */
typedef void (*ble_cli_handler_t)(const char *line);

esp_err_t ble_manager_set_cli_handler(ble_cli_handler_t handler);

/** Write console output back to the client (CLI OUT notify, MTU-chunked). */
esp_err_t ble_manager_cli_write(const char *data, size_t len);

/* ---- stream channels (ble_http, ble_j2534, ...) ------------------------------
 * A channel = one IN characteristic (write + write-no-rsp, ENC|AUTHEN) and
 * one OUT characteristic (indicate and/or notify, the owner decides which
 * it allows) appended to the FFF0 service in the order of the UUIDs (not of
 * the registrations: BLE_API.md 2), 16-bit UUIDs on the FFF0 base
 * (odd = device -> app, even = app -> device, like FFF1/FFF2). Byte-stream
 * semantics: BLE adds no framing, the owner's protocol does. Registration
 * is PRE-START only (the GATT table is built at ble_manager_start()); the
 * registry survives runtime stop/start cycles (interface_manager). Bounded
 * registry (standard §12). Documented for app developers in BLE_API.md;
 * NimBLE backend only.
 *
 * OUT mode (2026-09-22): the APP picks it with the CCCD it writes on the
 * OUT characteristic. Indications = one PDU in flight, confirmed end to
 * end, no app-side flow control needed, slow (one 490 B unit per two
 * connection intervals). Notifications = the controller packs several
 * PDUs per connection event (2x-10x faster, PHY-scaled), the owner's
 * protocol MUST carry app-side credits and a per-frame counter: the LL is
 * reliable, but a stack can drop a PDU it already accepted (measured: the
 * controller dropped notifications when its heap-allocated ACL TX buffer
 * failed, fixed with CONFIG_BT_CTRL_BLE_STATIC_ACL_TX_BUF_NB=12; a phone
 * stack can drop when it is slow). A protocol of measurements that are
 * worth nothing late (imu_manager's live data, 2026-12-16) needs the
 * counter but no credits: a lost frame shows in it and in the samples'
 * times. A channel registered with out_modes 0 or INDICATE only keeps
 * today's contract. */

#define BLE_MANAGER_CHANNEL_MAX       6    /* bounded registry: 4 until the
                                              third channel ("imu", FFF9 /
                                              FFFA) left one place free; a
                                              registry keeps two (§12)     */
#define BLE_MANAGER_CHANNEL_WRITE_MAX 490  /* one ATT write from the app  */
#define BLE_MANAGER_CHANNEL_RX_MIN    2048 /* smallest accepted rx_size   */

/* OUT direction modes: a bitmask in the descriptor (what the owner
   allows) and the single live value the central selected via its CCCD */
#define BLE_MANAGER_CH_OUT_NONE       0    /* not subscribed              */
#define BLE_MANAGER_CH_OUT_INDICATE   1    /* CCCD 0x0002                 */
#define BLE_MANAGER_CH_OUT_NOTIFY     2    /* CCCD 0x0001 (wins if both)  */

typedef enum
{
    BLE_MANAGER_CH_CONNECTED = 0,  /* link up, NOT yet secured: unusable  */
    BLE_MANAGER_CH_SECURED,        /* enc + authen: bytes flow from here  */
    BLE_MANAGER_CH_DISCONNECTED,   /* link down: reads return <0 once     */
} ble_manager_channel_event_t;

/** Runs in the BT host task: set a flag / give a notification, never
 *  block and never call back into ble_manager. */
typedef void (*ble_manager_channel_event_cb_t)(int id,
                                               ble_manager_channel_event_t evt,
                                               void *arg);

typedef struct
{
    const char *name;        /* "http", "j2534" - status/CLI label        */
    uint16_t    uuid_out;    /* 16-bit on the FFF0 base, notify           */
    uint16_t    uuid_in;     /* 16-bit on the FFF0 base, write            */
    uint8_t    *rx_storage;  /* caller-owned StreamBuffer storage (PSRAM) */
    size_t      rx_size;     /* >= BLE_MANAGER_CHANNEL_RX_MIN             */
    ble_manager_channel_event_cb_t on_event; /* nullable                  */
    void       *arg;
    uint8_t     out_modes;   /* BLE_MANAGER_CH_OUT_* mask the owner allows;
                                0 = INDICATE only (the pre-2026-09-22
                                contract). The GATT properties follow it. */
} ble_manager_channel_desc_t;

typedef struct
{
    uint32_t rx_bytes;
    uint32_t tx_bytes;
    uint32_t rx_overflow;    /* writes (partially) dropped: buffer full   */
    uint32_t tx_timeouts;    /* notify credit waits that expired          */
    uint32_t tx_link_down;   /* writes refused: no secured link           */
    uint32_t tx_notifications; /* PDUs sent as notifications              */
    uint32_t tx_indications; /* PDUs sent (and confirmed) as indications  */
    size_t   rx_pending;     /* bytes waiting in the StreamBuffer         */
    uint8_t  out_mode;       /* live BLE_MANAGER_CH_OUT_* (0 = unsubscribed) */
} ble_manager_channel_stats_t;

/** ESP_ERR_INVALID_STATE after start; ESP_ERR_NO_MEM when the registry is
 *  full (logged E, §12); ESP_ERR_INVALID_ARG on a bad descriptor or a
 *  UUID already in use (incl. FFF1/FFF2). */
esp_err_t ble_manager_channel_register(const ble_manager_channel_desc_t *desc,
                                       int *out_id);

/** Read up to n bytes, blocking up to timeout_ms. Returns bytes read
 *  (>0), 0 on timeout, <0 when the link is down or the id is unknown -
 *  the j2534 transport read contract. Bytes left over from a previous
 *  link are discarded on the first read after it dropped. One reader
 *  task per channel. */
int ble_manager_channel_read(int id, uint8_t *buf, size_t n,
                             uint32_t timeout_ms);

/** Write n bytes as MTU-sized PDUs in the OUT mode the central selected
 *  (ble_manager_channel_out_mode): indications are confirmed one at a
 *  time, notifications are queued with a bounded ENOMEM retry; both wait
 *  up to BLM_CHANNEL_TX_WAIT_MS per PDU. Returns n, or <0: -1 no secured
 *  link / unknown id, -2 credit timeout (a prefix may have been sent).
 *  Never call from the BT host task. */
int ble_manager_channel_write(int id, const uint8_t *buf, size_t n);

/** The live OUT mode of channel id (BLE_MANAGER_CH_OUT_*): what the
 *  central's CCCD selected among the owner's out_modes; INDICATE when it
 *  has not subscribed (writes still go out as indications, as before). */
uint8_t ble_manager_channel_out_mode(int id);

/** "none" | "indicate" | "notify" (status / logs). */
const char *ble_manager_channel_out_name(uint8_t mode);

/** Largest payload of one OUT PDU on the current link: min(490, MTU-3).
 *  20 when nothing is connected. */
uint16_t ble_manager_channel_pdu_max(void);

esp_err_t ble_manager_channel_stats(int id, ble_manager_channel_stats_t *out);

/** Registry occupancy for WICAN CAPS / /api/status health.caps (§12). */
void ble_manager_channel_capacity(size_t *used, size_t *cap);

/** The data pipe's two loss counters, since boot (2026-11-18: until then
 *  they stood in the session's log line only): @p rx_drops = writes of the
 *  app that found the subscriber's queue full, @p tx_drops = units handed
 *  to ble_manager_send() that found no room in the transmit queue and were
 *  dropped whole (a unit is what the bridge hands over in one call). Either may be
 *  NULL. `/api/bridges` shows them on the bridge that uses the `ble` jack. */
void ble_manager_pipe_drops(uint32_t *rx_drops, uint32_t *tx_drops);

/* ---- the scan arbiter (2026-12-28; README "The scan arbiter") ----------------
 * One passive scan for the whole firmware, owned by name ("addon:<id>").
 * It never stops advertising or a phone link: the controller runs it in an
 * activity of its own, or refuses it (ESP_FAIL). It needs the
 * full or custom memory profile with a scan cache. It ends by itself, with
 * its owner told through the state callback, when Bluetooth stops. Reports
 * are delivered inline on the Bluetooth host task: the callback must only
 * copy and wake, never block. */

#define BLE_MANAGER_SCAN_OWNER_LEN 24   /* "addon:" + 15 + NUL fit        */

typedef struct
{
    uint16_t interval_ms, window_ms; /* 0 = the defaults 100 / 30; interval
                                        20..10240, window 3..interval     */
    bool active;                     /* v1: false only (passive)          */
    bool dup_filter;                 /* the controller's duplicate filter: on,
                                        each device reports once per scan on
                                        this build (an add-on that wants a
                                        beacon's repeats asks for false, which
                                        costs the host task a call for every
                                        report on air)                    */
} ble_manager_scan_params_t;

typedef struct
{
    uint8_t addr[6];                 /* as printed: addr[0] is the first
                                        octet of "aa:bb:cc:dd:ee:ff"      */
    uint8_t addr_type;               /* NimBLE BLE_ADDR_*                 */
    int8_t  rssi;
    uint8_t len;                     /* 0..31                             */
    uint8_t data[31];                /* the raw advertising payload       */
    uint8_t event_type;              /* BLE_HCI_ADV_RPT_EVTYPE_*          */
} ble_manager_adv_t;

typedef void (*ble_manager_adv_cb_t)(const ble_manager_adv_t *adv, void *ctx);

/** Start the scan for @p owner. ESP_ERR_INVALID_ARG (no owner, a window past
 *  the interval, an interval out of range), ESP_ERR_NOT_SUPPORTED (active
 *  scan asked; or the memory profile has no scan cache), ESP_ERR_INVALID_STATE
 *  (Bluetooth off, stopping or not ready, or a scan runs already), ESP_FAIL (the
 *  controller has no free activity). ble_manager_scan_error() has the
 *  sentence. */
esp_err_t ble_manager_scan_start(const char *owner,
                                 const ble_manager_scan_params_t *p,
                                 ble_manager_adv_cb_t cb, void *ctx);

/** Stop @p owner's scan: when it returns, @p cb is not running and will
 *  not be called again. ESP_OK when @p owner does not scan;
 *  ESP_ERR_INVALID_STATE when another owner does. Never from the host task. */
esp_err_t ble_manager_scan_stop(const char *owner);

/** A scan runs; @p owner (may be NULL) gets its name. */
bool ble_manager_scanning(char *owner, size_t len);

/** Extended reports (more than 31 bytes, or not complete) dropped since boot:
 *  this build's host delivers every report as an extended one and the
 *  callback takes legacy-size payloads (2026-12-28). */
uint32_t ble_manager_scan_ext_dropped(void);

/** Times the arbiter started a scan again by itself since boot (a scan that
 *  ended under its owner, 2026-12-29). A count that changes means the
 *  controller's duplicate filter started over: add-ons that filter
 *  duplicates in software start over with it. */
uint32_t ble_manager_scan_restarts(void);

/** The sentence of the last refused ble_manager_scan_start(): valid until
 *  the next refusal. */
const char *ble_manager_scan_error(void);

/** The stack runs (the setting is on and the start went through): the
 *  runtime truth, where ble_manager_is_enabled() is the setting. */
bool ble_manager_is_running(void);

/** The stack runs and its host is in sync (2026-12-28): a scan can start
 *  now, Bluetooth advertises. false while it comes up, during a host reset
 *  and while it goes down; the state callback fires on each change. */
bool ble_manager_is_ready(void);

/** The memory profile word: "lean", "full" or "custom". */
const char *ble_manager_ram_profile(void);

/** The ONE listener for a change of the state above (link up or down,
 *  secured, the stack on or off, a scan begun or ended): a hint, read the
 *  state again. Called from the host task and from others: set a flag and
 *  wake, never block. NULL takes it away. */
typedef void (*ble_manager_state_cb_t)(void);
void ble_manager_set_state_cb(ble_manager_state_cb_t cb);

/** Who is behind a shared scan owner (2026-12-28): the add-ons share one
 *  scan as the owner "addons". @p fn copies up to @p max ids into @p ids
 *  and returns how many; GET /api/ble shows them as scan_addons. NULL takes
 *  it away. Called from the HTTP task: short, no blocking. */
#define BLE_MANAGER_SCAN_USER_LEN 16
typedef size_t (*ble_manager_scan_users_fn)(char (*ids)[BLE_MANAGER_SCAN_USER_LEN],
                                            size_t max);
void ble_manager_set_scan_users_cb(ble_manager_scan_users_fn fn);

/* ---- the central (2026-12-30; README "The central") ---------------------------
 * A generic Bluetooth LE central for owners that connect to a device and read,
 * write and subscribe by UUID ("addon:<id>" like the scan arbiter's owners).
 * It knows nothing of add-ons. Open devices only: a link never pairs and never
 * bonds (a device that asks to pair has its link ended). Needs the full or a
 * custom profile with room for a connection (not lean). Events are delivered
 * inline on the Bluetooth host task: the callback must only copy and wake,
 * never block and never call back into these functions. Up to
 * BLE_MANAGER_CENTRAL_MAX links, one connect at a time; a connect pauses the
 * scan arbiter's scan (its owner sees no change) and resumes it when the
 * connect is over. */

#define BLE_MANAGER_CENTRAL_MAX 2   /* links ble_manager lets owners hold */
#define BLE_MANAGER_CENTRAL_WHY 96  /* the buffer of a refusal's sentence (the caller's own) */

typedef struct
{
    uint8_t addr[6];                 /* as printed, like ble_manager_adv_t */
    uint8_t addr_type;               /* NimBLE BLE_ADDR_*: 0 public, 1 random */
} ble_manager_peer_t;

typedef enum
{
    BLE_MANAGER_CEV_UP,              /* connected; mtu is the agreed one       */
    BLE_MANAGER_CEV_FAILED,          /* the connect did not complete           */
    BLE_MANAGER_CEV_DOWN,            /* the link ended (also after FAILED never) */
    BLE_MANAGER_CEV_READ,
    BLE_MANAGER_CEV_WRITTEN,
    BLE_MANAGER_CEV_NOTIFY,
    BLE_MANAGER_CEV_SUBSCRIBED,
    BLE_MANAGER_CEV_DISCOVERED,      /* 2026-12-31: services and characteristics found */
} ble_manager_cev_kind_t;

/* status of an event: 0 = ok, else one of these words (ble_manager_central_
   error_text); BLE_MANAGER_CERR_ATT_BASE + n = the device's ATT error n */
#define BLE_MANAGER_CERR_TIMEOUT       1    /* "timeout"                      */
#define BLE_MANAGER_CERR_NOT_FOUND     2    /* "not_found": uuid not on device */
#define BLE_MANAGER_CERR_DISCONNECTED  3    /* "disconnected": link ended first */
#define BLE_MANAGER_CERR_PAIRING       4    /* "pairing_refused": it asked to pair */
#define BLE_MANAGER_CERR_NO_ROOM       5    /* "no_room": the controller is full */
#define BLE_MANAGER_CERR_CONNECT       6    /* "connect_failed": reason has HCI's */
#define BLE_MANAGER_CERR_BT_OFF        7    /* "bluetooth_off": stack stopped or reset */
#define BLE_MANAGER_CERR_TOO_MANY      8    /* "too_many_services": cache is full */
#define BLE_MANAGER_CERR_FAILED        9    /* "failed": another stack error    */
#define BLE_MANAGER_CERR_NO_BUFFERS    10   /* "no_buffers": the stack had none */
#define BLE_MANAGER_CERR_CANCELLED     11   /* "cancelled": the owner cancelled */
#define BLE_MANAGER_CERR_NOT_SUPPORTED 12   /* "not_supported": cannot notify   */
#define BLE_MANAGER_CERR_ATT_BASE      0x100

typedef struct
{
    ble_manager_cev_kind_t kind;
    uint8_t link;                    /* 1..BLE_MANAGER_CENTRAL_MAX             */
    uint32_t op;                     /* the op id the call returned (0 for UP/DOWN/NOTIFY/FAILED) */
    int status;                      /* 0 ok; else BLE_MANAGER_CERR_*; on DOWN
                                        0 or the cause (PAIRING, BT_OFF)       */
    uint16_t mtu;                    /* UP                                      */
    uint8_t svc[16], chr[16];        /* NOTIFY/READ/WRITTEN/SUBSCRIBED: the uuids, air order */
    uint16_t len;
    const uint8_t *data;             /* READ/NOTIFY, valid only during the call */
    uint8_t reason;                  /* DOWN/FAILED: HCI reason                 */
    uint8_t more;                    /* DISCOVERED: 1 = the list was cut (2026-12-31); 0 else */
} ble_manager_cev_t;

/* DISCOVERED (2026-12-31): @c data is an array of ble_manager_disc_entry_t, @c len
   entries, valid only during the call. A service entry is followed by its
   characteristics, then the next service. Discovery stops at 24 services or 128
   entries: the event then has status 0 and @c more 1. */
#define BLE_MANAGER_DISC_SVC         0
#define BLE_MANAGER_DISC_CHR         1
#define BLE_MANAGER_DISC_MAX_SVC     24
#define BLE_MANAGER_DISC_MAX_ENTRIES 128

typedef struct
{
    uint8_t kind;                    /* BLE_MANAGER_DISC_SVC or _CHR            */
    uint8_t props;                   /* characteristic properties byte; 0 for a service */
    uint8_t uuid[16];                /* air order, like the rest of the API     */
    uint16_t handle;                 /* service: start handle; characteristic: value handle */
} ble_manager_disc_entry_t;

typedef void (*ble_manager_cev_cb_t)(const ble_manager_cev_t *ev, void *ctx);

/* A call that is refused returns the error and, when @p why is not NULL, copies
 * the sentence into it (BLE_MANAGER_CENTRAL_WHY bytes, the caller's own: it was
 * one string for all callers). The calls that name a link take its owner: a link
 * number is reused at once, so a request on a link that is not the owner's is
 * refused (`that Bluetooth connection is not open`). */

/** Connect to @p p for @p owner. @p timeout_ms 1000..10000 (the host's own
 *  connect timeout), @p mtu 23..247 (a wish: the build's preferred MTU is
 *  kept, the agreed one is reported on UP). UP or FAILED follows. The link
 *  number comes back in @p link_out at once. ESP_ERR_INVALID_ARG,
 *  ESP_ERR_INVALID_STATE (off or not ready, a connect in progress, a link to
 *  that address exists), ESP_ERR_NOT_SUPPORTED (lean profile),
 *  ESP_ERR_NO_MEM (all links held), ESP_FAIL (the controller has no room, or
 *  another host error). */
esp_err_t ble_manager_central_connect(const char *owner, const ble_manager_peer_t *p,
                                      uint16_t timeout_ms, uint16_t mtu,
                                      ble_manager_cev_cb_t cb, void *ctx,
                                      uint8_t *link_out, char *why);
/** Ends the link (a connect in progress is cancelled); DOWN (reason 0x16) or
 *  FAILED follows. */
esp_err_t ble_manager_central_disconnect(const char *owner, uint8_t link, char *why);
/** Queue a read (ble_gattc_read_long, up to 512 bytes); READ follows. Four
 *  requests wait per link (ESP_ERR_NO_MEM); one runs at a time. */
esp_err_t ble_manager_central_read(const char *owner, uint8_t link, const uint8_t svc[16],
                                   const uint8_t chr[16], uint32_t *op_out, char *why);
/** Queue a discovery of everything the device has (2026-12-31): every primary
 *  service and its characteristics. Same queue, owner and link checks as a read;
 *  one DISCOVERED event follows. Does not fill the cache read/write/subscribe use. */
esp_err_t ble_manager_central_discover(const char *owner, uint8_t link, uint32_t *op_out,
                                       char *why);
/** Queue a write of 0..512 bytes; WRITTEN follows. Without response the data
 *  must fit MTU-3 (ESP_ERR_INVALID_SIZE otherwise). */
esp_err_t ble_manager_central_write(const char *owner, uint8_t link, const uint8_t svc[16],
                                    const uint8_t chr[16], const uint8_t *d,
                                    size_t n, bool response, uint32_t *op_out, char *why);
/** Queue a write of the CCCD (notify, or indicate when that is all the
 *  characteristic has; off clears it); SUBSCRIBED follows, then NOTIFY events. */
esp_err_t ble_manager_central_subscribe(const char *owner, uint8_t link, const uint8_t svc[16],
                                        const uint8_t chr[16], bool on,
                                        uint32_t *op_out, char *why);
/** Every link of @p owner ended; when it returns the owner's callback is not
 *  running and is never called again (no DOWN either). Never from the host
 *  task. */
void ble_manager_central_end_owner(const char *owner);
/** Links held by @p owner; NULL = all. */
size_t ble_manager_central_links(const char *owner);
/** The words of an event status ("timeout", "not_found", ..., an ATT error's
 *  name); "" for 0. A constant. */
const char *ble_manager_central_error_text(int status);

/** GET /api/ble: link state + the channel registry with its counters
 *  (components/HTTP_API.md 6e15). Call before http_server_manager_start(). */
esp_err_t ble_manager_register_http(void);

#ifdef __cplusplus
}
#endif
