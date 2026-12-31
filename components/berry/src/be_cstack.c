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
 * @file be_cstack.c
 * @brief A guard for the C stack of the task that runs a Berry VM
 *        (2026-12-30). Not part of upstream Berry: see PROVENANCE.md.
 *
 * Berry recurses in C where the source or the data nests: a native call
 * into Berry code (tostring(), load(), destructors), the parser, json.load
 * and json.dump. Berry bounds its own value stack, not the C stack, and a
 * task stack of 12 or 16 KB in PSRAM overflows long before. A task that
 * runs a VM names the lowest address its stack may reach; past it these
 * points raise runtime_error instead of overflowing.
 */
#include <stddef.h>

#include "berry_port.h"

#ifdef ESP_PLATFORM
#include "sdkconfig.h"
#endif

#if defined(ESP_PLATFORM) && !defined(CONFIG_IDF_TARGET_LINUX)
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include <stdbool.h>

#define GUARDS 4

/* the add-on and script tasks register at boot, perhaps at once */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;

/* written by each guarded task for itself, read by the same task */
static struct
{
    const void *task;
    const char *floor;
} s_guard[GUARDS];

void berry_port_cstack_guard(const void *floor)
{
    const void *t = xTaskGetCurrentTaskHandle();
    int free_at = -1;
    bool done = false;

    portENTER_CRITICAL(&s_mux);

    for (int i = 0; i < GUARDS && !done; i++)
    {
        if (s_guard[i].task == t)
        {
            s_guard[i].floor = (const char *)floor;
            done = true;
        }
        else if (free_at < 0 && s_guard[i].task == NULL)
        {
            free_at = i;
        }
    }

    if (!done && free_at >= 0 && floor != NULL)
    {
        s_guard[free_at].floor = (const char *)floor;
        s_guard[free_at].task = t;
        done = true;
    }

    portEXIT_CRITICAL(&s_mux);

    if (!done && floor != NULL)
    {
        ESP_LOGW("berry", "C-stack guard: %d tasks are guarded already", GUARDS);
    }
}

int berry_port_cstack_low(void)
{
    volatile char probe = 0;
    const void *t = xTaskGetCurrentTaskHandle();

    for (int i = 0; i < GUARDS; i++)
    {
        if (s_guard[i].task == t)
        {
            return s_guard[i].floor != NULL &&
                   (const char *)&probe < s_guard[i].floor;
        }
    }

    return 0;
}

#else   /* the host suites and the add-on harness: one floor per thread */

static __thread const char *s_floor;

void berry_port_cstack_guard(const void *floor)
{
    s_floor = (const char *)floor;
}

int berry_port_cstack_low(void)
{
    /* the frame itself: under ASan a local's address may be on its fake stack */
    return s_floor != NULL && (const char *)__builtin_frame_address(0) < s_floor;
}

#endif
