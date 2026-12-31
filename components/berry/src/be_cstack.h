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
 * @file be_cstack.h
 * @brief The C-stack guard's check (2026-12-30, be_cstack.c; not upstream Berry):
 * raise runtime_error where Berry recurses in C, before the task's stack
 * runs out.
 */
#ifndef BE_CSTACK_H
#define BE_CSTACK_H

#include "berry.h"

int berry_port_cstack_low(void);

#define BE_CSTACK_CHECK(vm)                                                 \
    do                                                                      \
    {                                                                       \
        if (berry_port_cstack_low())                                        \
        {                                                                   \
            be_raise((vm), "runtime_error", "nesting too deep for the stack"); \
        }                                                                   \
    } while (0)

#endif
