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
 * @file addon_vm_credit.h
 * @brief Credit for a long computation in C during an add-on's call
 *        (addon_vm.c, 2026-12-31).
 */
#pragma once

#include <stdint.h>

/** @p us of computing on addon_run (a crypto key exchange) is not charged to
 *  the running call's limit: it comes out of the call's I/O credit (500 ms a
 *  call), so the stop's wait holds. The 10 s CPU budget is still charged. */
void addon_vm_compute(int64_t us);
