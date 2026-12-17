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
 * @file ext_manager.h
 * @brief Boot hooks for optional component packs, several per build.
 *
 * A build can carry extra component packs: a sibling repository
 * meatpi-components-<suffix> beside meatpi-components is added to the
 * build by the firmware's root CMakeLists. Each pack component joins the
 * boot sequence with one line in a source file,
 *
 *     WICAN_EXTENSION(my_pack, 100, .init = my_pack_init,
 *                     .start = my_pack_start);
 *
 * and one line in its CMakeLists, after idf_component_register():
 *
 *     ext_manager_register_extension(my_pack)
 *
 * which keeps the descriptor in the image (an object file that nothing
 * references is otherwise left out of the link). The descriptors sit in
 * a linker section; ext_manager collects them at boot and calls them in
 * `order` (lower first, the name breaks a tie). A stock build has none
 * and every hook does nothing.
 *
 * Contract with main (the phase each hook runs in):
 *   - ext_manager_init()       the init phase, after the core managers'
 *     *_init: settings can still register, bridge_manager's registry
 *     exists, nothing is started. Runs every pack's init_early first,
 *     then every pack's init.
 *   - ext_manager_init_late()  after every component's init, right
 *     before the settings apply pass: event_manager's registries hold
 *     the firmware's own entries, and sources, actions, values, statuses
 *     and settings can still be registered (rules and settings are
 *     checked in the apply pass, so they see them).
 *   - ext_manager_start()      the start phase, after can_manager_start
 *     (the bus handle exists) and before bridge_manager pulls its
 *     endpoints.
 *   - ext_manager_start_late() right before event_manager_start: every
 *     other feature (USB, the console, the filesystem) is up.
 *   - ext_manager_stop()       the ordered shutdown before sleep, after
 *     uds_manager_stop and before can_manager_stop. Every pack's
 *     on_sleep runs first (all packs still up), then every pack's stop,
 *     in reverse order.
 *   - on_restart              from esp_restart(), through one shutdown
 *     handler that ext_manager registers when a pack has the hook.
 *
 * A pack whose init_early, init or init_late fails gets no further call
 * (no later init, no start, no stop) and the failure is logged. Every
 * other pack carries on.
 */
#pragma once

#include <stddef.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The packs ext_manager runs at most (more are refused at boot). */
#define EXT_MANAGER_MAX 16

/** One pack's boot hooks. Every hook is optional (NULL). */
typedef struct
{
    const char *name;               /**< the pack's name, unique      */
    int         order;              /**< lower runs first             */
    esp_err_t (*init_early)(void);
    esp_err_t (*init)(void);
    esp_err_t (*init_late)(void);
    esp_err_t (*start)(void);
    esp_err_t (*start_late)(void);
    esp_err_t (*stop)(void);
    void      (*on_sleep)(void);
    void      (*on_restart)(void);
} ext_manager_ext_t;

/* The section the descriptors' pointers go to. The linux target (host
 * tests) needs a name that is a C identifier for the linker's
 * __start_/__stop_ symbols; the device's linker fragment (linker.lf)
 * places ".wican_ext". */
#if defined(__linux__)
#define EXT_MANAGER_SECTION "wican_ext"
#else
#define EXT_MANAGER_SECTION ".wican_ext"
#endif

/**
 * Declare a pack. @p id is a C identifier (the pack's name), @p ord its
 * order, then the hooks as designated initialisers. The pointer
 * wican_ext_<id> is what ext_manager_register_extension(<id>) keeps.
 */
#define WICAN_EXTENSION(id, ord, ...)                                       \
    static const ext_manager_ext_t s_wican_ext_desc_##id =                  \
    {                                                                       \
        .name = #id, .order = (ord), __VA_ARGS__                            \
    };                                                                      \
    const ext_manager_ext_t *const wican_ext_##id                           \
        __attribute__((used, section(EXT_MANAGER_SECTION))) =               \
        &s_wican_ext_desc_##id

/** Every pack's init_early, then every pack's init. */
esp_err_t ext_manager_init(void);

/** Every pack's init_late (the firmware's own registrations are in; the
 *  registries and settings are still open). */
esp_err_t ext_manager_init_late(void);

/** Every pack's start (CAN is running by now). */
esp_err_t ext_manager_start(void);

/** Every pack's start_late (the rest of the device is up). */
esp_err_t ext_manager_start_late(void);

/** Every pack's on_sleep, then every pack's stop in reverse order. */
esp_err_t ext_manager_stop(void);

/** The packs in this build (after ext_manager_init). */
size_t ext_manager_count(void);

/** The name of pack @p i in the order they run; NULL past the end. */
const char *ext_manager_name(size_t i);

#ifdef __cplusplus
}
#endif
