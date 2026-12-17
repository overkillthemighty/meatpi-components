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
 * @file ext_manager_private.h
 * @brief The pack table (ext_manager_table.c, pure and host-tested) that
 *        ext_manager.c fills from the linker section.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#include "ext_manager.h"

typedef enum
{
    EXT_PHASE_INIT_EARLY = 0,
    EXT_PHASE_INIT,
    EXT_PHASE_INIT_LATE,
    EXT_PHASE_START,
    EXT_PHASE_START_LATE,
    EXT_PHASE_ON_SLEEP,
    EXT_PHASE_STOP,
    EXT_PHASE_ON_RESTART,
    EXT_PHASE_COUNT,
} ext_phase_t;

/** Why a descriptor of the section was left out of the table. */
typedef enum
{
    EXT_SKIP_NONE = 0,
    EXT_SKIP_NULL,      /* an empty slot or a descriptor without a name */
    EXT_SKIP_DUPLICATE, /* a second pack with a name already taken      */
    EXT_SKIP_FULL,      /* more than EXT_MANAGER_MAX packs              */
} ext_skip_t;

/** Called for each descriptor left out (may be NULL). */
typedef void (*ext_skip_fn_t)(const ext_manager_ext_t *ext, ext_skip_t why);

/** Called after each hook that returned an error (may be NULL). */
typedef void (*ext_fail_fn_t)(const ext_manager_ext_t *ext, ext_phase_t ph,
                              esp_err_t err);

typedef struct
{
    const ext_manager_ext_t *ext[EXT_MANAGER_MAX];
    bool   failed[EXT_MANAGER_MAX]; /* an init hook failed: no more calls */
    size_t n;
} ext_table_t;

/**
 * Build @p t from the section's @p n pointers: NULL entries and nameless
 * descriptors are left out, a second descriptor with a name already taken
 * is left out, at most EXT_MANAGER_MAX are kept (the first in order: past
 * that the pack that runs last is left out). Sorted by order, then by
 * name. Returns the number kept.
 */
size_t ext_table_build(ext_table_t *t, const ext_manager_ext_t *const *in,
                       size_t n, ext_skip_fn_t on_skip);

/**
 * Run phase @p ph over the table: in order, except EXT_PHASE_STOP, which
 * runs in reverse. A failed init_early, init or init_late marks the pack
 * failed, and a failed pack gets no further call of any phase. Returns
 * ESP_OK, or the first error a hook returned (every hook runs anyway).
 */
esp_err_t ext_table_run(ext_table_t *t, ext_phase_t ph, ext_fail_fn_t on_fail);

/** True when a pack in the table has a hook for @p ph. */
bool ext_table_has(const ext_table_t *t, ext_phase_t ph);

/** The phase's name for a log line ("init", "start_late", ...). */
const char *ext_phase_name(ext_phase_t ph);
