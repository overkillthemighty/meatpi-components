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
 * @file tx_log.h
 * @brief The transmit log (2026-12-07, private build): a timestamped record
 *        of everything the firmware puts toward the vehicle, kept in a PSRAM
 *        ring and appended to /sd/txlog/ so it survives the reboot of every
 *        wake. One CSV-ish line per event:
 *        `uptime_ms,epoch_ms,task,kind,payload` (kind: chip, can, note).
 *
 *        Every entry point is TASK CONTEXT ONLY (never an ISR) and returns
 *        fast: a line is copied into the ring under a short mutex wait, the
 *        SD card is touched only by the writer task. The component knows
 *        nothing of obd_chip or can_manager: the composition root hands
 *        their hooks to the functions below.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    uint32_t lines;          /**< lines recorded since init                 */
    uint32_t dropped_lines;  /**< lines pushed out of the ring by newer ones*/
    uint32_t lock_drops;     /**< lines lost to a busy ring lock            */
    uint32_t lost_lines;     /**< lines pushed out before the card had them */
    uint32_t ring_pending;   /**< bytes not yet appended to the SD file     */
    uint32_t bytes_written;  /**< bytes appended to the SD files            */
    uint32_t write_errors;   /**< short writes / open failures              */
    uint32_t file_part;      /**< the part number of this boot's file       */
} tx_log_stats_t;

/** Create the ring and start the low-priority writer. This boot's file id
 *  comes from the card (/sd/txlog/next_id, see the README), not from the
 *  restart tracker: that count restarts at 1 after a power cycle. */
esp_err_t tx_log_init(void);

/** Bytes just written to the OBD chip (obd_uart_set_tx_hook's shape). Lines
 *  are put together up to CR/LF. */
void tx_log_chip_bytes(const uint8_t *data, size_t len);

/** One frame given to the CAN driver (can_manager_set_tx_hook's shape). */
void tx_log_can_frame(uint32_t id, bool ext, bool rtr, uint8_t dlc,
                      const uint8_t *data);

/** A free-form event line (kind `note`). */
void tx_log_note(const char *fmt, ...) __attribute__((format(printf, 1, 2)));

/** Passing @p text through a `%s` note (can_manager_set_note_hook's shape). */
void tx_log_note_text(const char *text);

/** True once the wall clock is right: lines then carry epoch_ms. */
void tx_log_set_clock_valid(bool valid);

/** Append what is pending to the SD file now and wait up to @p timeout_ms.
 *  ESP_OK also when there was nothing to write or no card (the ring keeps
 *  the lines); ESP_ERR_TIMEOUT when the writer did not finish in time. */
esp_err_t tx_log_flush(uint32_t timeout_ms);

/** Flush, then keep the writer off /sd until tx_log_resume_files(): when it
 *  returns ESP_OK the writer is idle and will not open, write or close
 *  anything on the card (the sleep sequence calls it right before the card
 *  is unmounted). ESP_ERR_TIMEOUT when the flush or the writer's current
 *  write did not finish in time. */
esp_err_t tx_log_suspend_files(uint32_t timeout_ms);
void tx_log_resume_files(void);

/** Copy whole lines from *cursor into @p out (at most @p cap bytes) and
 *  advance it; start with *cursor = 0. Lines wiped by tx_log_clear() are
 *  skipped. Returns the bytes copied, 0 when nothing is new. */
size_t tx_log_read(char *out, size_t cap, uint64_t *cursor);

/** Hide what the ring holds now from tx_log_read(); the SD files are not
 *  touched, and lines not yet appended to them still go to the card. */
void tx_log_clear(void);

void tx_log_get_stats(tx_log_stats_t *out);

/** GET/DELETE /api/txlog (GET takes ?since=<uptime_ms>). */
esp_err_t tx_log_register_http(void);

#ifdef __cplusplus
}
#endif
