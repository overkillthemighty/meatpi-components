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
 * @file addon_logsd.h
 * @brief The pure parts of two permissions (2026-12-18): `logger` (the name
 *        rule, an add-on's name table and write rate: addon_logger_core.c)
 *        and `sd` (the file name rule, the quota and file-count accounting,
 *        the card's room: addon_sd_core.c). Host-tested; the bindings and
 *        the card's I/O are glue (addon_bind_logger.c, addon_bind_sd.c,
 *        addon_sd.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- logger (addon_logger_core.c) -------------------------------------- */

#define ADDON_LOGGER_NAMES_MAX  16      /* distinct names an add-on writes   */
#define ADDON_LOGGER_NAME_LEN   32      /* 31 characters + NUL               */
#define ADDON_LOGGER_RATE_MAX   20      /* writes a window                   */
#define ADDON_LOGGER_WINDOW_MS  10000

typedef struct
{
    char    name[ADDON_LOGGER_NAMES_MAX][ADDON_LOGGER_NAME_LEN];
    uint8_t n;                          /* names taken                       */
    int64_t window_ms;                  /* start of the window, 0 = none     */
    uint8_t in_window;                  /* writes let through in it          */
} addon_logger_t;

typedef enum
{
    ADDON_LOGGER_OK = 0,
    ADDON_LOGGER_NAMES,                 /* a 17th distinct name              */
    ADDON_LOGGER_RATE,                  /* over 20 writes in 10 s            */
} addon_logger_verdict_t;

/** A logger name: 1 to 31 of a-z, 0-9 and _. */
bool addon_logger_name_ok(const char *name);

/**
 * One write of @p name (already addon_logger_name_ok) at @p now_ms: a name
 * the add-on has not written yet is taken into its table. A refusal takes
 * nothing: a refused name is not remembered, a refused write does not
 * count in the window.
 */
addon_logger_verdict_t addon_logger_admit(addon_logger_t *l, const char *name,
                                          int64_t now_ms);

/** The reason word logger.error() gives for @p v: "names" or "rate". */
const char *addon_logger_reason(addon_logger_verdict_t v);

/* ---- sd (addon_sd_core.c) ----------------------------------------------- */

#define ADDON_SD_NAME_MAX       31      /* a file's name, characters         */
#define ADDON_SD_FILES_MAX      32
#define ADDON_SD_CALL_MAX       16384   /* bytes a write or a read           */
#define ADDON_SD_CARD_MIN_FREE  (64ull * 1024 * 1024)

/* sd.error() words */
#define ADDON_SD_NO_CARD        "no_card"
#define ADDON_SD_NAME           "name"
#define ADDON_SD_QUOTA          "quota"
#define ADDON_SD_TOO_BIG        "too_big"
#define ADDON_SD_FILES          "files"
#define ADDON_SD_CARD_FULL      "card_full"
#define ADDON_SD_NOT_FOUND      "not_found"
#define ADDON_SD_IO             "io"

typedef struct
{
    bool     scanned;                   /* used and files are known          */
    uint32_t used;                      /* bytes in its folder               */
    uint8_t  files;                     /* files in its folder               */
} addon_sd_acct_t;

/** A file name of the add-on's folder: 1 to 31 of A-Z a-z 0-9 . _ -, not
 *  starting with '.', not ending in ".tmp" (the atomic write's temp file). */
bool addon_sd_name_ok(const char *name);

/**
 * May a write take the file to @p new_size bytes? @p exists, @p old_size:
 * the file now; @p call_len: the bytes this call brings; @p quota_kb the
 * add-on's quota; @p card_free the card's free bytes. NULL: yes. Otherwise
 * the sd.error() word: too_big, card_full, files, quota (in that order).
 */
const char *addon_sd_admit(const addon_sd_acct_t *a, uint32_t quota_kb,
                           bool exists, uint32_t old_size, uint32_t new_size,
                           size_t call_len, uint64_t card_free);

/** A file went from @p old_size (@p existed) to @p new_size bytes. */
void addon_sd_account_set(addon_sd_acct_t *a, bool existed, uint32_t old_size,
                          uint32_t new_size);

/** A file of @p old_size bytes was removed. */
void addon_sd_account_remove(addon_sd_acct_t *a, uint32_t old_size);

/** Bytes left of the quota (0 when over it). */
uint32_t addon_sd_free(const addon_sd_acct_t *a, uint32_t quota_kb);

/** The folder of add-on @p id on the card, "/sd/addons/<id>", into @p out.
 *  false: @p id is not an add-on id (nothing is written) or @p cap is too
 *  small. Only a valid id gives a path, so a delete can never reach
 *  "/sd/addons" itself (2026-12-30; addon_sd_core.c). */
bool addon_sd_folder_path(const char *id, char *out, size_t cap);
