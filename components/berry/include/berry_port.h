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
 * @file berry_port.h
 * @brief The ESP glue of the vendored Berry VM (berry_esp_port.c) that a
 *        component may use: the heap hook.
 *
 * Every Berry VM allocates through berry_port_malloc/realloc/free (PSRAM,
 * see berry_conf.h). A heap hook sees each of those calls, so an engine
 * can charge a VM's blocks to a budget and refuse past it: the add-on
 * engine caps each add-on's PSRAM this way. Berry answers a refused block
 * as it answers an empty heap: it collects garbage, tries once more, then
 * raises a memory error inside the VM's protected call.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct
{
    /** May the VM take @p more bytes now? false fails the allocation.
     *  Called on the allocating task, before the heap is asked. */
    bool (*admit)(size_t more);

    /** A block of @p freed bytes was given back and/or one of @p taken
     *  bytes was taken (the heap's own size of each block). */
    void (*account)(size_t freed, size_t taken);
} berry_port_heap_hook_t;

/**
 * Set the one heap hook (NULL: none). Set it once, before a VM that it
 * must see is created; the hook runs for every VM on every task and
 * picks the calls it charges itself (by task, say). Not for ISRs.
 */
void berry_port_set_heap_hook(const berry_port_heap_hook_t *hook);

/** The C-stack guard (2026-12-30, src/be_cstack.c): the calling task's
 *  stack may not go below @p floor while it runs Berry. Past it a native
 *  call into Berry, the parser, json.load and json.dump raise
 *  runtime_error "nesting too deep" instead of overflowing the stack.
 *  Call it from the task itself, before its first VM; NULL turns it off.
 *  Four tasks at most. */
void berry_port_cstack_guard(const void *floor);

/** Non-zero when the calling task is guarded and below its floor. */
int berry_port_cstack_low(void);

#ifdef __cplusplus
}

#endif
