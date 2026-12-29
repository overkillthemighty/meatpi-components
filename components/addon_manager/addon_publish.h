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
 * @file addon_publish.h
 * @brief The `publish` permission (2026-12-29): an add-on's number into the
 *        car-value table that AutoPID's polled parameters and scripts'
 *        `setvalue()` values live in (autopid_set_script_value()), so it
 *        reaches the HA push, MQTT, the data logger, the dashboard and the
 *        `autopid.param` events. The argument rules and the add-on's list
 *        of published names are pure (addon_publish_core.c, host-tested);
 *        the binding is addon_bind_publish.c.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "addon_manager_private.h"

#define ADDON_PUB_NAMES_MAX     12          /* the pool scripts share      */
#define ADDON_PUB_NAME_LEN      32          /* 31 characters + NUL         */
#define ADDON_PUB_UNIT_MAX      7           /* characters of a unit        */
#define ADDON_PUB_TTL_DEFAULT   300         /* seconds                     */
#define ADDON_PUB_TTL_MIN       1
#define ADDON_PUB_TTL_MAX       86400

/** The sentence of the value_error for a bad ttl_s. */
#define ADDON_PUB_TTL_SENTENCE \
    "ttl_s must be 1 to 86400 (seconds until the value is gone)"

/** The type_error sentence of a wrong argument list. */
#define ADDON_PUB_USAGE "publish(name, value[, unit[, ttl_s]])"

/** What an add-on has published (PSRAM, made at its first publish, freed
 *  when it stops). */
typedef struct addon_pub
{
    addon_rate_t rate;                  /* its calls: 10 a second, burst 20 */
    uint32_t     dropped;               /* calls over that rate             */
    uint8_t      n;
    char         name[ADDON_PUB_NAMES_MAX][ADDON_PUB_NAME_LEN];
} addon_pub_t;

/** @p v seconds as ttl_s: a whole number 1 to 86400 (a real such as 60.0
 *  counts). false: not (NaN, inf, 0, fractional, out of range). */
bool addon_pub_ttl(double v, uint32_t *out);

/** A unit: NULL, or 7 characters at most. */
bool addon_pub_unit_ok(const char *unit);

/** The line of a refused publish of @p name for @p err (autopid's answer)
 *  into @p out: "publish <name>: ..." (the name cut at 31 characters). A
 *  code with no sentence of its own gets a general one. */
void addon_pub_refusal(esp_err_t err, const char *name, char *out,
                       size_t len);

/** @p name is among what @p p has published. */
bool addon_pub_has(const addon_pub_t *p, const char *name);

/** @p name was published: kept once. A 13th distinct name (some of the 12
 *  expired by their ttl) drops the oldest from the list. */
void addon_pub_note(addon_pub_t *p, const char *name);

/** @p name was unpublished: off the list. false: it was not on it. */
bool addon_pub_forget(addon_pub_t *p, const char *name);

typedef esp_err_t (*addon_pub_clear_fn)(const char *name);

/** Every name on the list cleared through @p clear, then the list is
 *  empty. @return the names given to @p clear. */
unsigned addon_pub_clear_all(addon_pub_t *p, addon_pub_clear_fn clear);

/* addon_bind_publish.c */
void addon_bind_publish_register(struct bvm *vm);

/** @p s stopped, crashed or was disabled (addon_run): what it published is
 *  cleared now, its list freed. */
void addon_publish_stopped(addon_slot_t *s);
