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
 * @file addon_tramp.c
 * @brief The trampolines, all of them here: em_status_read_t, an
 *        action's run and a settings descriptor's on_apply take no
 *        context argument, so each add-on entry gets a fixed function
 *        that knows its number: st0..st7 (statuses), act0..act15
 *        (actions), ap0..ap7 (settings, one an add-on slot).
 *
 * A `void *ctx` on em_status_read_t, em_action_t.run and
 * settings_descriptor_t.on_apply upstream would remove this file: the
 * registration would pass the slot instead.
 */
#include "addon_tramp.h"

#include "addon_manager_private.h"

#define ST(k) \
    static bool st##k(void) { return addon_reg_status(k); }
#define ACT(k) \
    static esp_err_t act##k(const cJSON *with, const em_event_t *trigger) \
    { (void)trigger; return addon_reg_action(k, with); }
#define AP(k) \
    static esp_err_t ap##k(const cJSON *settings) \
    { return addon_settings_apply(k, settings); }

ST(0) ST(1) ST(2) ST(3) ST(4) ST(5) ST(6) ST(7)
ACT(0) ACT(1) ACT(2) ACT(3) ACT(4) ACT(5) ACT(6) ACT(7)
ACT(8) ACT(9) ACT(10) ACT(11) ACT(12) ACT(13) ACT(14) ACT(15)
AP(0) AP(1) AP(2) AP(3) AP(4) AP(5) AP(6) AP(7)

static const em_status_read_t STATUS[] =
{
    st0, st1, st2, st3, st4, st5, st6, st7,
};

static const addon_action_run_t ACTION[] =
{
    act0, act1, act2, act3, act4, act5, act6, act7,
    act8, act9, act10, act11, act12, act13, act14, act15,
};

static const addon_apply_t APPLY[] =
{
    ap0, ap1, ap2, ap3, ap4, ap5, ap6, ap7,
};

_Static_assert(sizeof(STATUS) / sizeof(STATUS[0]) == ADDON_STATUSES_MAX,
               "one status trampoline per engine status");
_Static_assert(sizeof(ACTION) / sizeof(ACTION[0]) == ADDON_ACTIONS_MAX,
               "one action trampoline per engine action");
_Static_assert(sizeof(APPLY) / sizeof(APPLY[0]) == ADDON_MAX,
               "one on_apply trampoline per add-on slot");

em_status_read_t addon_tramp_status(uint8_t k)
{
    return (k < ADDON_STATUSES_MAX) ? STATUS[k] : NULL;
}

addon_action_run_t addon_tramp_action(uint8_t k)
{
    return (k < ADDON_ACTIONS_MAX) ? ACTION[k] : NULL;
}

addon_apply_t addon_tramp_apply(uint8_t slot)
{
    return (slot < ADDON_MAX) ? APPLY[slot] : NULL;
}
