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

/** @file tx_log_private.h
 *  @brief Between tx_log.c (the ring) and tx_log_file.c (the SD writer). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#define TXL_RING_BYTES  (64 * 1024) /* PSRAM: some 600 lines of 100 bytes */

#define TXL_HIWATER     8192u /* pending bytes that wake the writer */

/** The writer's read: every line, wiped or not. */
size_t txl_priv_read(uint64_t *cursor, char *out, size_t cap);
uint64_t txl_priv_pending(uint64_t cursor);

/** The writer has the ring up to @p cursor on the card. */
void txl_priv_set_watch(uint64_t cursor);

/** Lines pushed out of the ring before the writer had them, since the last
 *  call. */
uint32_t txl_priv_take_lost(void);

/** A whole `note` line (with newline) for @p text, stamped now. */
size_t txl_priv_note_line(char *out, size_t cap, const char *text);

/** Report a chip line still waiting for its CR when it is older than 1 s (or
 *  always, with @p force). */
void txl_priv_housekeeping(bool force);

/** The writer's counters, surfaced by tx_log_get_stats(). */
void txl_priv_file_stats(uint32_t *written, uint32_t *errors, uint32_t *part,
                         uint32_t *pending, uint32_t *lost);

/** The SD writer (tx_log_file.c). */
esp_err_t txl_file_start(void);
void txl_file_kick(void); /* pending reached the high-water mark */
bool txl_file_armed(void); /* a kick would be heard: card in, not suspended */
esp_err_t txl_file_flush(uint32_t timeout_ms);
esp_err_t txl_file_suspend(uint32_t timeout_ms);
void txl_file_resume(void);
