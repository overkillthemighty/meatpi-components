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
 * @file can_core_hooks.c
 * @brief 2026-12-07 (private build, transmit log): the observer hooks of the
 *        shared-bus core, task context only. A transmitted frame and a node
 *        event (init, listen-only <-> normal, bitrate) are reported to the
 *        installed hook; unset = no cost beyond one pointer read.
 */
#include <stdarg.h>
#include <stdio.h>

#include "can_core.h"
#include "can_core_private.h"

static void (*s_tx_hook)(uint32_t id, bool ext, bool rtr, uint8_t dlc,
                         const uint8_t *data);
static void (*s_note_hook)(const char *text);

void can_core_set_tx_hook(void (*hook)(uint32_t id, bool ext, bool rtr,
                                       uint8_t dlc, const uint8_t *data))
{
    s_tx_hook = hook;
}

void can_core_set_note_hook(void (*hook)(const char *text))
{
    s_note_hook = hook;
}

void can_core_note(const char *fmt, ...)
{
    void (*hook)(const char *text) = s_note_hook;

    if (hook == NULL)
    {
        return;
    }

    char text[80];
    va_list ap;

    va_start(ap, fmt);
    vsnprintf(text, sizeof(text), fmt, ap);
    va_end(ap);
    hook(text);
}

void can_core_tx_note(const can_core_frame_t *frame)
{
    void (*hook)(uint32_t id, bool ext, bool rtr, uint8_t dlc,
                 const uint8_t *data) = s_tx_hook;

    if (hook != NULL)
    {
        hook(frame->id, frame->ext, frame->rtr, frame->dlc, frame->data);
    }
}
