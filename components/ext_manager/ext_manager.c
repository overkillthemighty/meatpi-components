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
 * @file ext_manager.c
 * @brief The packs' boot hooks (see ext_manager.h): the descriptors in the
 *        linker section, sorted once (ext_manager_table.c) and called
 *        phase by phase from main.
 */
#include "ext_manager.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#if !defined(__linux__)
#include "esp_attr.h"
#include "esp_system.h"
#endif

#include "ext_manager_private.h"

static const char *TAG = "ext_manager";

/* The section's bounds. On the device the linker fragment's SURROUND
 * makes them; on the linux target GNU ld makes __start_/__stop_ for a
 * section named like a C identifier. Weak: no pack, no section. */
#if defined(__linux__)
extern const ext_manager_ext_t *const __start_wican_ext[] __attribute__((weak));
extern const ext_manager_ext_t *const __stop_wican_ext[] __attribute__((weak));
#define EXT_SECTION_START __start_wican_ext
#define EXT_SECTION_END   __stop_wican_ext
#define EXT_STATE_ATTR
#else
extern const ext_manager_ext_t *const _wican_ext_start[];
extern const ext_manager_ext_t *const _wican_ext_end[];
#define EXT_SECTION_START _wican_ext_start
#define EXT_SECTION_END   _wican_ext_end
#define EXT_STATE_ATTR    EXT_RAM_BSS_ATTR
#endif

static ext_table_t s_table EXT_STATE_ATTR;
static bool s_built EXT_STATE_ATTR;

static void on_skip(const ext_manager_ext_t *ext, ext_skip_t why)
{
    const char *name = (ext != NULL && ext->name != NULL) ? ext->name : "?";

    switch (why)
    {
        case EXT_SKIP_DUPLICATE:
            ESP_LOGE(TAG, "pack %s is in the build twice: the second one "
                     "is not run", name);
            break;
        case EXT_SKIP_FULL:
            ESP_LOGE(TAG, "pack %s is not run: a build runs %d packs at "
                     "most", name, EXT_MANAGER_MAX);
            break;
        default:
            ESP_LOGE(TAG, "a pack without a name is not run");
            break;
    }
}

static void on_fail(const ext_manager_ext_t *ext, ext_phase_t ph,
                    esp_err_t err)
{
    if (ph == EXT_PHASE_INIT_EARLY || ph == EXT_PHASE_INIT ||
        ph == EXT_PHASE_INIT_LATE)
    {
        ESP_LOGE(TAG, "pack %s: %s failed (%s): the pack is not run any "
                 "further", ext->name, ext_phase_name(ph), esp_err_to_name(err));
        return;
    }

    ESP_LOGW(TAG, "pack %s: %s failed (%s)", ext->name, ext_phase_name(ph),
             esp_err_to_name(err));
}

static void build_once(void)
{
    if (s_built)
    {
        return;
    }

    s_built = true;

    const ext_manager_ext_t *const *start = EXT_SECTION_START;
    const ext_manager_ext_t *const *end = EXT_SECTION_END;

    if (start == NULL || end == NULL || end < start)
    {
        (void)ext_table_build(&s_table, NULL, 0, NULL);
        return;
    }

    (void)ext_table_build(&s_table, start, (size_t)(end - start), on_skip);

    for (size_t i = 0; i < s_table.n; i++)
    {
        ESP_LOGI(TAG, "pack %u/%u: %s (order %d)", (unsigned)(i + 1),
                 (unsigned)s_table.n, s_table.ext[i]->name,
                 s_table.ext[i]->order);
    }
}

#if !defined(__linux__)
static void on_shutdown(void)
{
    (void)ext_table_run(&s_table, EXT_PHASE_ON_RESTART, NULL);
}
#endif

esp_err_t ext_manager_init(void)
{
    build_once();

    if (s_table.n == 0)
    {
        return ESP_OK;
    }

#if !defined(__linux__)
    /* one shutdown handler for every pack, and only when one wants it:
       IDF keeps few of them */
    if (ext_table_has(&s_table, EXT_PHASE_ON_RESTART) &&
        esp_register_shutdown_handler(on_shutdown) != ESP_OK)
    {
        ESP_LOGW(TAG, "no shutdown handler free: the packs' on_restart "
                 "is not called");
    }
#endif

    esp_err_t early = ext_table_run(&s_table, EXT_PHASE_INIT_EARLY, on_fail);
    esp_err_t init = ext_table_run(&s_table, EXT_PHASE_INIT, on_fail);

    return (early != ESP_OK) ? early : init;
}

esp_err_t ext_manager_init_late(void)
{
    build_once();
    return ext_table_run(&s_table, EXT_PHASE_INIT_LATE, on_fail);
}

esp_err_t ext_manager_start(void)
{
    build_once();
    return ext_table_run(&s_table, EXT_PHASE_START, on_fail);
}

esp_err_t ext_manager_start_late(void)
{
    build_once();
    return ext_table_run(&s_table, EXT_PHASE_START_LATE, on_fail);
}

esp_err_t ext_manager_stop(void)
{
    build_once();
    (void)ext_table_run(&s_table, EXT_PHASE_ON_SLEEP, NULL);
    return ext_table_run(&s_table, EXT_PHASE_STOP, on_fail);
}

size_t ext_manager_count(void)
{
    build_once();
    return s_table.n;
}

const char *ext_manager_name(size_t i)
{
    build_once();
    return (i < s_table.n) ? s_table.ext[i]->name : NULL;
}
