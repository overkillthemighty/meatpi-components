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
/** @file script_engine_action_core.h  action()'s warning line (pure, 2026-12-28). */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

/** The one log line for action(@p name) that returned @p err (not ESP_OK):
 *  NOT_FOUND "action(<name>): no such action, or its add-on has no handler
 *  for it", NOT_SUPPORTED "...: not callable from a script", INVALID_STATE
 *  "...: its add-on is not running", NO_MEM "...: the action queue is full,
 *  or out of memory", else "action(<name>) failed (<esp_err_to_name>)".
 *  Cut to @p len. */
void se_action_warning(const char *name, esp_err_t err, char *out, size_t len);

/* The rate of action() (2026-12-28): 4 calls in a window of 1000 ms, all
   scripts together, so a script cannot crowd rules out of an add-on's
   action queue. The window opens at its first call. */
#define SE_ACTION_RATE_MAX        4
#define SE_ACTION_RATE_WINDOW_MS  1000

typedef struct
{
    uint32_t start_ms;
    uint8_t  n;
    bool     open;
} se_action_rate_t;

/** True and counted when a call at @p now_ms is within the rate. */
bool se_action_rate_ok(se_action_rate_t *st, uint32_t now_ms);

/** "action(<name>): too many calls (4 a second)". */
void se_action_limit_warning(const char *name, char *out, size_t len);
