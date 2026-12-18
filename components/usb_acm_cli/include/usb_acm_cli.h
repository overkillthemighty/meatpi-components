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
 * @file usb_acm_cli.h
 * @brief USB serial (CDC-ACM) host: a plain USB GPS receiver, and the
 *        ESPNetLink dongle's management console.
 *
 * Whatever CDC-ACM device the USB host binds is read by one task. A device
 * that streams NMEA 0183 (a u-blox receiver) becomes a GPS source: its fix
 * feeds `GET /api/gps`, the autopid `gps_*` parameters and so Home
 * Assistant, the destinations, the dashboard and the logger. The ESPNetLink
 * (a composite device: RNDIS/NCM = the LTE data path, CDC-ACM = its own
 * console with an `esp>` prompt) is talked to only when the console switch
 * is on: `POST /api/usb/acm/cmd`, the `acm` CLI, a bridge_manager endpoint
 * `acm` (raw passthrough), and a `gps -p -j` poll every 5 s.
 *
 * The USB host itself is owned by usb_host_manager/usb_eth_host; this
 * component only registers the CDC-ACM class callbacks CherryUSB invokes
 * on attach/detach. Settings ("usb_acm_cli", version 2): `gps` (read a USB
 * GPS receiver, default true), `console` (the ESPNetLink console over USB,
 * default false; version 1's `enabled`), `cli`.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "usb_acm_gps.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t usb_acm_cli_init(void);
esp_err_t usb_acm_cli_start(void);
esp_err_t usb_acm_cli_stop(void);

/** True while a CDC-ACM device is attached and bound. */
bool usb_acm_cli_connected(void);

/** True while a device is bound AND the RX task reads it (either switch on):
 *  a bound device nobody reads is not "reading". */
bool usb_acm_cli_reading(void);

/** The two switches as applied at boot (settings v2, 2026-10-11). */
bool usb_acm_cli_gps_enabled(void);     /* a USB GPS receiver is read        */
bool usb_acm_cli_console_enabled(void); /* the ESPNetLink console is talked to */

/** "console" (a prompt-driven console such as the ESPNetLink's, polled with
 *  `gps -p -j` while the console switch is on) or "nmea" (a GNSS receiver
 *  streaming NMEA 0183 sentences, parsed as they arrive, nothing sent to it;
 *  2026-10-07). Decided by the first well-formed sentence after the device
 *  attached. */
const char *usb_acm_cli_mode(void);

/** Well-formed NMEA sentences read from the device since it attached. */
uint32_t usb_acm_cli_nmea_sentences(void);

/**
 * The GPS fix GET /api/gps serves: the first live one of the sources in
 * the order of the `gps_sources` setting (2026-12-02; default "usb,link,car":
 * a receiver's NMEA or the dongle's periodic `gps -p -j` poll on the USB
 * connector, then the registered link and car getters). Cache reads: never
 * issues USB, never blocks. @p out->valid is false
 * when no device is attached or there is no live fix; @p out->age_ms is the
 * age of a valid fix. ESP_ERR_INVALID_ARG on NULL.
 */
esp_err_t usb_acm_cli_gps_get(usb_acm_gps_t *out);

/**
 * Sink invoked after each fix refresh (RX or poll task context) with the
 * freshly parsed fix: main wires it to the autopid publisher so GPS
 * becomes first-class autopid parameters. The sink MUST NOT block or
 * touch storage. NULL unregisters. ONE sink.
 */
typedef void (*usb_acm_gps_sink_t)(const usb_acm_gps_t *fix);
void usb_acm_cli_set_gps_sink(usb_acm_gps_sink_t sink);

/**
 * Secondary fix provider consulted by usb_acm_cli_gps_get() (and so by
 * `GET /api/gps`) whenever the cache has no live fix: main wires
 * espnetlink_link's HTTP-polled cache here so the WiFi-modem topology
 * (USB data cut, no console) serves the same route. Same getter contract
 * as usb_acm_cli_gps_get(). NULL unregisters.
 */
typedef esp_err_t (*usb_acm_gps_source_t)(usb_acm_gps_t *out);
void usb_acm_cli_set_gps_fallback(usb_acm_gps_source_t source);

/**
 * Register the getter of @p src (2026-12-02): USB_ACM_GPS_SRC_LINK (what
 * usb_acm_cli_set_gps_fallback() sets) or USB_ACM_GPS_SRC_CAR; the USB
 * connector's is this component's own cache. usb_acm_cli_gps_get() asks
 * them in the order of the `gps_sources` setting and serves the first live
 * fix; a source left out of that list is never asked. NULL unregisters.
 */
void usb_acm_cli_set_gps_source(usb_acm_gps_src_t src,
                                usb_acm_gps_source_t source);

/** usb_acm_cli_gps_get() and the source it served (@p src, may be NULL;
 *  USB_ACM_GPS_SRC_COUNT when none had a live fix). */
esp_err_t usb_acm_cli_gps_get_src(usb_acm_gps_t *out, usb_acm_gps_src_t *src);

/**
 * Send @p line (a trailing CR is appended if missing) to the ACM console
 * and collect the response until the dongle's `esp>` prompt, or 2 s of
 * quiet (prompt-less output), or @p timeout_ms elapses. Serialized.
 * ESP_ERR_NOT_SUPPORTED while the console switch is off (nothing is sent),
 * ESP_ERR_INVALID_STATE if no device or busy.
 */
esp_err_t usb_acm_cli_command(const char *line, char *resp, size_t resp_cap,
                              size_t *resp_len, uint32_t timeout_ms);

esp_err_t usb_acm_cli_register_http(void); /* /api/usb/acm, /api/usb/acm/cmd, /api/gps */

/**
 * A raw tap on the port for another component (2026-12-09, mesh_link):
 * @p queue (a FreeRTOS QueueHandle_t of bridge_chunk_t, bridge_manager.h)
 * receives a copy of every RX chunk, exactly as the `acm` bridge endpoint's
 * subscribers do; a full queue drops the chunk. Taps and bridge
 * subscribers share 2 slots: ESP_ERR_NO_MEM when both are taken. The RX
 * task runs only while `gps` or `console` is on.
 */
esp_err_t usb_acm_cli_tap(void *queue);
esp_err_t usb_acm_cli_untap(void *queue);

/** Raw write to the bound device through the shared TX lock (no CR added,
 *  works with the console switch off). ESP_ERR_INVALID_STATE: none bound. */
esp_err_t usb_acm_cli_tap_write(const uint8_t *data, size_t len);

/* ---- the serial claim (2026-12-18) ------------------------------------------
 *
 * One owner at a time takes the port for a protocol of its own (a radio, a
 * GPS puck's binary protocol, a modem, a Modbus adapter), whatever the chip
 * behind it (CDC-ACM or the CP210x bridge). While a claim
 * exists: every byte read goes to the owner only (NMEA is paused, the
 * request/response console and the `acm` bridge get nothing, and the
 * bridge refuses subscribers), and the RX task runs whatever the two
 * switches say. A claim is refused while the console switch is on: the
 * port is the ESPNetLink's console then.
 */

#define USB_ACM_OWNER_LEN 24            /* 23 characters + NUL               */

typedef struct
{
    /**
     * Bytes from the device, on the RX task: MUST NOT block, take a lock
     * held for long, or touch storage. @p gap: idle_ms or more of quiet
     * came before them, measured as they arrived; a quiet line with no
     * bytes at all is one call with @p len 0 and @p gap true, once per
     * quiet period. @p dropped: bytes lost since the last call (the owner
     * took fewer than it was given). @p t_ms: their arrival (ms since
     * boot). @return the bytes taken; the rest are dropped.
     */
    size_t (*rx)(const uint8_t *data, size_t len, bool gap, uint32_t dropped,
                 int64_t t_ms, void *ctx);
    /** The device went away (the USB host's task; never blocks). The claim
     *  stays until released; a device that comes back is the owner's again
     *  (@p attached). Either may be NULL. No callback may call the claim
     *  functions below: they are called with the claim's lock held. */
    void (*detached)(void *ctx);
    void (*attached)(void *ctx);
} usb_acm_owner_t;

/**
 * Take the port for @p owner (1 to 23 characters), with gap marking after
 * @p idle_ms of quiet (0: none; 60 s at most). Exclusive. With @p vid :
 * @p pid not 0:0 the port is taken only while that device is bound,
 * judged under the claim's lock against the IDs set before the device is
 * published (no window in which another device's IDs pass).
 * @return ESP_OK; ESP_ERR_INVALID_STATE when another owner holds it
 *         (usb_acm_cli_claimed_by() names it), the component has not
 *         started, or no device is bound for a vid:pid claim;
 *         ESP_ERR_NOT_FOUND: the bound device is another one;
 *         ESP_ERR_NOT_SUPPORTED while the console switch is on;
 *         ESP_ERR_INVALID_ARG; ESP_ERR_NO_MEM (the reader's DMA buffers).
 */
esp_err_t usb_acm_cli_claim(const char *owner, const usb_acm_owner_t *ops,
                            void *ctx, uint32_t idle_ms, uint16_t vid,
                            uint16_t pid);

/** Give the port back. Once it returns, @p ops is never called again.
 *  ESP_ERR_INVALID_STATE when @p owner does not hold it. */
esp_err_t usb_acm_cli_release(const char *owner);

/**
 * The line of the device (CDC SET_LINE_CODING, then DTR and RTS together
 * in one SET_CONTROL_LINE_STATE; on a CP210x SET_LINE_CTL and one SET_MHS:
 * an ESP32's auto-reset circuit sees no half state). @p parity 'n', 'o',
 * 'e', 'm' or 's'; @p stop 1 or 2 (15: 1.5). The owner only; blocks for
 * the chip's control transfers (two on CDC-ACM, three on a CP210x).
 */
esp_err_t usb_acm_cli_line(const char *owner, uint32_t baud, uint8_t bits,
                           char parity, uint8_t stop, bool dtr, bool rts);

/**
 * Write @p len bytes for the owner, waiting @p timeout_ms in all at most.
 * @p written (may be NULL): what went out. ESP_ERR_TIMEOUT when not all of
 * it did; ESP_ERR_INVALID_STATE without a device or for another owner.
 */
esp_err_t usb_acm_cli_write(const char *owner, const uint8_t *data,
                            size_t len, uint32_t timeout_ms, size_t *written);

/** The owner's name into @p out; false (and "") when the port is free. */
bool usb_acm_cli_claimed_by(char *out, size_t len);

/** The bound device, as an owner sees it. */
typedef struct
{
    bool        present;
    uint16_t    vid;
    uint16_t    pid;
    uint32_t    attaches;               /* devices bound since boot          */
    const char *kind;                   /* "cdc" or "cp210x"                 */
} usb_acm_device_t;

void usb_acm_cli_device(usb_acm_device_t *out);

#ifdef __cplusplus
}
#endif
