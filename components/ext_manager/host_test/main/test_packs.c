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
 * @file test_packs.c
 * @brief Three test packs in the section, beside the two example packs:
 *        each hook appends "<pack>.<phase> " to a trace the suite reads.
 *        t_fail's init fails, so it must get no further call.
 */
#include <stdio.h>
#include <string.h>

#include "ext_manager.h"

char g_trace[512];

static void trace(const char *what)
{
    size_t len = strlen(g_trace);

    snprintf(g_trace + len, sizeof(g_trace) - len, "%s ", what);
}

#define TRACE_HOOK(fn, text, rc)                                            \
    static esp_err_t fn(void)                                               \
    {                                                                       \
        trace(text);                                                        \
        return (rc);                                                        \
    }

#define TRACE_VOID(fn, text)                                                \
    static void fn(void)                                                    \
    {                                                                       \
        trace(text);                                                        \
    }

TRACE_HOOK(first_early, "t_first.init_early", ESP_OK)
TRACE_HOOK(first_init, "t_first.init", ESP_OK)
TRACE_HOOK(first_late, "t_first.init_late", ESP_OK)
TRACE_HOOK(first_start, "t_first.start", ESP_OK)
TRACE_HOOK(first_slate, "t_first.start_late", ESP_OK)
TRACE_HOOK(first_stop, "t_first.stop", ESP_OK)
TRACE_VOID(first_sleep, "t_first.on_sleep")
TRACE_VOID(first_restart, "t_first.on_restart")

TRACE_HOOK(fail_init, "t_fail.init", ESP_FAIL)
TRACE_HOOK(fail_late, "t_fail.init_late", ESP_OK)
TRACE_HOOK(fail_start, "t_fail.start", ESP_OK)
TRACE_HOOK(fail_stop, "t_fail.stop", ESP_OK)
TRACE_VOID(fail_sleep, "t_fail.on_sleep")

TRACE_HOOK(last_init, "t_last.init", ESP_OK)
TRACE_HOOK(last_slate, "t_last.start_late", ESP_OK)
TRACE_HOOK(last_stop, "t_last.stop", ESP_OK)
TRACE_VOID(last_sleep, "t_last.on_sleep")

/* declared first, runs last; t_first is declared last and runs first */
WICAN_EXTENSION(t_last, 300,
                .init = last_init,
                .start_late = last_slate,
                .stop = last_stop,
                .on_sleep = last_sleep);

WICAN_EXTENSION(t_fail, 50,
                .init = fail_init,
                .init_late = fail_late,
                .start = fail_start,
                .stop = fail_stop,
                .on_sleep = fail_sleep);

WICAN_EXTENSION(t_first, -5,
                .init_early = first_early,
                .init = first_init,
                .init_late = first_late,
                .start = first_start,
                .start_late = first_slate,
                .stop = first_stop,
                .on_sleep = first_sleep,
                .on_restart = first_restart);

/* ---- descriptors outside the section, for the table's own tests -------- */

TRACE_HOOK(syn_a_init, "syn_a.init", ESP_OK)
TRACE_HOOK(syn_a_start, "syn_a.start", ESP_OK)
TRACE_HOOK(syn_a_stop, "syn_a.stop", ESP_OK)
TRACE_VOID(syn_a_restart, "syn_a.on_restart")

TRACE_HOOK(syn_b_init, "syn_b.init", ESP_ERR_INVALID_STATE)
TRACE_HOOK(syn_b_start, "syn_b.start", ESP_OK)
TRACE_HOOK(syn_b_stop, "syn_b.stop", ESP_OK)

TRACE_HOOK(syn_c_init, "syn_c.init", ESP_OK)
TRACE_HOOK(syn_c_late, "syn_c.init_late", ESP_ERR_NO_MEM)
TRACE_HOOK(syn_c_start, "syn_c.start", ESP_OK)
TRACE_HOOK(syn_c_stop, "syn_c.stop", ESP_FAIL)

const ext_manager_ext_t g_syn_a =
{
    .name = "syn_a", .order = 10, .init = syn_a_init, .start = syn_a_start,
    .stop = syn_a_stop, .on_restart = syn_a_restart,
};

const ext_manager_ext_t g_syn_b =
{
    .name = "syn_b", .order = 10, .init = syn_b_init, .start = syn_b_start,
    .stop = syn_b_stop,
};

const ext_manager_ext_t g_syn_c =
{
    .name = "syn_c", .order = 5, .init = syn_c_init, .init_late = syn_c_late,
    .start = syn_c_start, .stop = syn_c_stop,
};
