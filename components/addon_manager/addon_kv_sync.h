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
 * @file addon_kv_sync.h
 * @brief The stores written before a planned restart (addon_kv_sync.c).
 */
#pragma once

#include <stdbool.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

/** True while a restart waits for the stores: addon_run reads it once at the
    start of a pass and writes every store in that pass. */
bool addon_kv_sync_wanted(void);

/** addon_run has written them: wanted is what the pass read at its start. */
void addon_kv_sync_done(bool wanted);

/** Register the pre-restart hook (from the boot task, once). halted: true
    once the add-ons are stopped for sleep (their stores are written then). */
void addon_kv_sync_start(TaskHandle_t run_task, const volatile bool *halted);
