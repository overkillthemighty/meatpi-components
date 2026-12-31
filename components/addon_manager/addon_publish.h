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

#define ADDON_PUB_NAMES_MAX     64          /* the most of the pool scripts
                                               share (script_values_max)  */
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
    uint32_t     dropped;               /* calls over that rate, in all     */
    uint32_t     unreported;            /* ... since the last W line        */
    int64_t      reported_ms;           /* when that line was written       */
    bool         reported;              /* a line was written once          */
    uint32_t     unpub_held;            /* unpublish refusals not yet said  */
    int64_t      unpub_ms;              /* when the last such line was      */
    bool         unpub_said;            /* one was written once             */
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

/** Is @p name still in the value table (not cleared, not expired)? */
typedef bool (*addon_pub_live_fn)(const char *name);

/** Clears @p name in the value table (the add-on's own value:
 *  autopid_clear_addon_value). */
typedef esp_err_t (*addon_pub_clear_fn)(const char *name);

/** @p name was published: kept once. With the list full (18), the names
 *  @p live says are gone (expired by their ttl, cleared by a script) are
 *  pruned first (2026-12-29); only when none is gone the oldest is
 *  dropped, though it may be live. @p live NULL: every name counts as live.
 *  2026-12-30: the live oldest name that is dropped is cleared through
 *  @p dropped (NULL: not), so its value does not sit in the table until
 *  its ttl with no way for the add-on to unpublish it. */
void addon_pub_note(addon_pub_t *p, const char *name, addon_pub_live_fn live,
                    addon_pub_clear_fn dropped);

/** @p name was unpublished: off the list. false: it was not on it. */
bool addon_pub_forget(addon_pub_t *p, const char *name);

/** The line of an unpublish of @p name that is not on the list: "unpublish
 *  <name>: not published by this add-on" (the name cut at 31 characters). */
void addon_pub_unpublish_refusal(const char *name, char *out, size_t len);

/** Interval of the over-rate W line after the first (2026-12-29). */
#define ADDON_PUB_REPORT_MS 60000

/** A call of @p what ("publish" or "unpublish") was dropped by the rate at
 *  @p now_ms: counted. true: a W line is due, written to @p out ("publish:
 *  37 calls over the rate (10 a second) dropped", the count since the last
 *  line); the first drop gives one at once, then at most one a minute. The
 *  caller writes the line whenever true comes back (the count restarts). */
bool addon_pub_over_rate(addon_pub_t *p, int64_t now_ms, const char *what,
                         char *out, size_t len);

/** An unpublish of @p name that is not on the list was refused at @p now_ms
 *  (2026-12-29). true: a W line is due, written to @p out: the sentence of
 *  addon_pub_unpublish_refusal(), with " (N more since the last line)"
 *  after it when others were held back. The first gives a line at once,
 *  then at most one a minute (ADDON_PUB_REPORT_MS) per add-on. */
bool addon_pub_unpublish_refused(addon_pub_t *p, int64_t now_ms,
                                 const char *name, char *out, size_t len);

/** Every name on the list cleared through @p clear, then the list is
 *  empty. @return the names given to @p clear. */
unsigned addon_pub_clear_all(addon_pub_t *p, addon_pub_clear_fn clear);

/* addon_bind_publish.c */
void addon_bind_publish_register(struct bvm *vm);

/** @p s stopped, crashed or was disabled (addon_run): what it published is
 *  cleared now, its list freed. */
void addon_pub_release(addon_slot_t *s);
