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
 * @file script_engine_value_core.c
 * @brief setvalue() argument rules, the pure part (2026-12-16).
 */
#include <stddef.h>

#include "script_engine_value_core.h"

const char *se_setvalue_ttl_check(long long ttl, uint32_t *out)
{
    if (ttl < 0)
    {
        return "setvalue(name, value[, unit[, ttl_s]]): ttl_s must be 0 or more";
    }

    *out = (ttl > 86400) ? 86400u : (uint32_t)ttl;
    return NULL;
}
