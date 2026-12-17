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
 * @file addon_tramp.h
 * @brief The trampolines (addon_tramp.c): fixed functions that give a
 *        status reader, an action's run and a settings descriptor's
 *        on_apply the add-on they belong to.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"
#include "esp_err.h"

#include "event_manager.h"

typedef esp_err_t (*addon_action_run_t)(const cJSON *with,
                                        const em_event_t *trigger);
typedef esp_err_t (*addon_apply_t)(const cJSON *settings);

/** Status reader number @p k (0 to ADDON_STATUSES_MAX - 1). */
em_status_read_t addon_tramp_status(uint8_t k);

/** Action run number @p k (0 to ADDON_ACTIONS_MAX - 1). */
addon_action_run_t addon_tramp_action(uint8_t k);

/** on_apply of add-on slot @p slot (0 to ADDON_MAX - 1). */
addon_apply_t addon_tramp_apply(uint8_t slot);
