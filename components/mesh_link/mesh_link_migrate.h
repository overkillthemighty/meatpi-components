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
 * @file mesh_link_migrate.h
 * @brief mesh_link settings migration, v1 -> v2 (pure, cJSON only, 2026-12-10).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "cJSON.h"

#define ML_SETTINGS_VERSION 2

/** Called once per `allow` item dropped, with its name and why. */
typedef void (*ml_dropped_fn)(const char *name, const char *why);

/**
 * From version 1 (the stricter v2 rules would otherwise fail validation at
 * boot, and the settings manager answers a failed validation with the
 * DEFAULTS, which wipes enabled / allow / report):
 *  - heartbeat_s above 600 becomes 600;
 *  - report_port 257 (ATAK_FORWARDER, refused since v2) becomes 256;
 *  - an `allow` item with a reserved name ("last" or a node id; refused
 *    since 2026-12-09, after v1 began) is DROPPED, @p dropped told;
 *  - while require_pki is true (or absent = default true), every `allow`
 *    item with no key is DROPPED (fail closed: a sender nobody pinned is not
 *    let in), @p dropped told for each; everything else is kept.
 * false = @p settings is not an object.
 */
bool ml_settings_migrate_doc(uint32_t from_version, cJSON *settings,
                             ml_dropped_fn dropped);
