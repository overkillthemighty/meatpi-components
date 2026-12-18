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

/** Internals shared across the usb_acm_cli .c files. */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "esp_err.h"

#include "usb_acm_gps.h"
#include "usb_acm_port.h"

/* ---- the serial port (usb_acm_cli.c), whatever chip is behind it -------- */

/** A chip back-end hands its bound instance over (the CDC-ACM run callback,
 *  usbh_cp210x_run). Line setup is the back-end's job, before this call. */
void usb_acm_cli_port_attach(usb_acm_port_kind_t kind, void *dev,
                             uint16_t vid, uint16_t pid, uint8_t intf);

/** The back-end's stop callback: clears the port if `dev` is the bound one. */
void usb_acm_cli_port_detach(void *dev);

/** May the ESPNetLink poll talk to the bound device (usb_acm_port_takes_poll). */
bool usb_acm_cli_takes_poll(void);

/** An empty anchor in usb_acm_cli_cdc.c, called at init: without a reference
 *  the linker never pulls that object and CherryUSB's weak usbh_cdc_acm_run/
 *  stop win (see the comment there). */
void usb_acm_cli_cdc_link(void);

/** "cdc_acm" / "cp210x" for the bound device, NULL when none. */
const char *usb_acm_cli_port(void);

/* the port's subscriber slots (add/remove a bridge_chunk_t queue, a
 * QueueHandle_t; usb_acm_cli_console.c) and raw TX through the TX lock
 * (usb_acm_cli.c), behind the public tap (usb_acm_cli_tap.c) */
esp_err_t usb_acm_cli_sub(void *queue, bool add);
esp_err_t usb_acm_cli_tx(const uint8_t *data, size_t len);

/* ---- the console and the `acm` endpoint (usb_acm_cli_console.c) ------------ */

/** The stream buffer and the locks. Init time. */
void usb_acm_cli_console_init(void);

/** A chunk from the device (the RX task): into the console's stream buffer
 *  and to the bridge subscribers. */
void usb_acm_cli_console_feed(const uint8_t *data, size_t len);

/** Register the `acm` bridge endpoint (start, console on). */
void usb_acm_cli_console_endpoint(void);

/** A tap owns the port's protocol (a mesh radio): the RX task then never
 *  feeds the NMEA reader, so a stranger's channel text holding an NMEA
 *  sentence cannot become the device's GPS fix (review 2026-12-09). */
bool usb_acm_cli_tapped(void);

/* CP210x bulk transfers (usb_acm_cli_cp210x.c; -1 if built without it) */
int usb_acm_cli_cp210x_in(void *dev, uint8_t *buf, uint32_t len,
                          uint32_t timeout_ms);
int usb_acm_cli_cp210x_out(void *dev, uint8_t *buf, uint32_t len,
                           uint32_t timeout_ms);

esp_err_t usb_acm_cli_register_cli(void);

/* ---- events (usb_acm_cli_events.c, 2026-12-15) ----------------------------- */

/** The status providers usb_gps and gps_fix. Init time. */
void usb_acm_cli_events_register(void);

/** After the port or the fix cache changed: status.changed on an edge. */
void usb_acm_cli_events_changed(void);

/* ---- settings (usb_acm_cli_settings.c) --------------------------------------- */

/** Register the "usb_acm_cli" descriptor with settings_manager. */
esp_err_t usb_acm_cli_settings_register(void);

bool usb_acm_cli_settings_gps(void);           /* read a USB GPS receiver (default on)  */
bool usb_acm_cli_settings_console(void);       /* talk to the ESPNetLink's console       */
bool usb_acm_cli_settings_is_configured(void); /* boot apply ran (std section 4.3)       */

/* ---- the fix cache and the dongle's poll task (usb_acm_cli_poll.c) ------------ */

/** Create the cache lock (init-time, before any task runs). */
esp_err_t usb_acm_cli_poll_init(void);

/** Start the ESPNetLink console poll task (`gps -p -j` every 5 s). Idempotent. */
esp_err_t usb_acm_cli_poll_start(void);

/** Idle the poll task (it never exits: a stop/start cycle cannot race it). */
void usb_acm_cli_poll_stop(void);

/** The one writer of the fix cache: NULL = no live fix. Any task context. */
void usb_acm_cli_gps_cache_set(const usb_acm_gps_t *fix);

/** Hand a fresh fix to the sink main wired (the autopid publisher), if any. */
void usb_acm_cli_gps_publish(const usb_acm_gps_t *fix);

/** The order of the GPS sources (the `gps_sources` setting, applied). */
void usb_acm_cli_gps_set_order(const usb_acm_gps_src_t *order, int n);

/* ---- the serial claim (usb_acm_cli_claim.c, 2026-12-18) ---------------------- */

struct cdc_line_coding;

/** The claim's lock and state. Init-time. */
void usb_acm_claim_init(void);

/** Whether an owner holds the port (any task, a plain read). */
bool usb_acm_claimed(void);

/** The RX task's turn while a claim exists: @p r bytes of @p data (r <= 0:
 *  none arrived) handed to the owner. false: no claim, the caller feeds
 *  the console, the bridge and NMEA as before. */
bool usb_acm_claim_rx(const uint8_t *data, int r, int64_t now_ms);

/** How long the RX task waits for bytes (the claim's gap marking). */
uint32_t usb_acm_claim_poll_ms(void);

/** A device about to be bound: its IDs, set under the claim's lock
 *  before the device is published. */
void usb_acm_claim_ids(uint16_t vid, uint16_t pid);

/** A device bound (after it is published) or gone: the owner hears. */
void usb_acm_claim_attached(void);
void usb_acm_claim_detached(void);

/* usb_acm_cli.c, for the claim */

/** The reader parked unless a switch or a claim wants it (a release). */
void usb_acm_cli_reader_settle(void);

/** The DMA buffers and the RX task, started when wanted. */
esp_err_t usb_acm_cli_reader_ensure(void);

/** Write through the DMA buffer, @p timeout_ms in all. */
esp_err_t usb_acm_cli_write_raw(const uint8_t *data, size_t len,
                                uint32_t timeout_ms, size_t *sent);

/** The claim's line(): @p lc on the bound chip, then DTR and RTS in one
 *  request. ESP_ERR_INVALID_STATE: none bound. */
esp_err_t usb_acm_cli_port_line(struct cdc_line_coding *lc, bool dtr,
                                bool rts);

/** The CP210x back-end's line setup (usb_acm_cli_cp210x.c; NOT_SUPPORTED
 *  when built without the driver). */
esp_err_t usb_acm_cli_cp210x_line(void *dev, struct cdc_line_coding *lc,
                                  bool dtr, bool rts);

/** Whether start() ran. */
bool usb_acm_cli_started(void);
