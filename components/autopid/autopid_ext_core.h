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
 * @file autopid_ext_core.h
 * @brief The external-value table, the pure part (2026-12-16): who owns a
 *        slot, when it expires, which puts are refused. No lock, no clock:
 *        the cache holds the lock and hands in `now_us`, so the host tests
 *        run it as it is.
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "autopid_private.h"

/* how many live values scripts and add-ons may hold together: the setting
   `script_values_max` (section autopid, 2026-12-29; 12, then 18, fixed) */
#define AP_SCRIPT_VALUES_DEFAULT 18
#define AP_SCRIPT_VALUES_LIMIT   64
#define AP_SYSTEM_VALUES         6  /* GPS: always room beside the scripts */
#define AP_MAX_EXTERNAL      (AP_SCRIPT_VALUES_LIMIT + AP_SYSTEM_VALUES) /* slots */

#define AP_EXT_OWNER_SYSTEM  0  /* autopid_publish_external(): GPS etc. */
#define AP_EXT_OWNER_SCRIPT  1  /* autopid_set_script_value() */

#define AP_EXT_ERR_FULL      (-1) /* no free slot */
#define AP_EXT_ERR_CAP       (-2) /* one live script value over the cap */
#define AP_EXT_ERR_OWNED     (-3) /* a script asked for a system name */
#define AP_EXT_ERR_NOTFOUND  (-4) /* clear: no live script slot of that name */

#define AP_EXT_TTL_MAX_S     86400

typedef struct
{
    char    name[AP_NAME_LEN];
    char    unit[AP_UNIT_LEN];
    double  value;
    int64_t ts_us;
    int64_t expires_us; /* 0 = never */
    uint8_t owner;
    bool    valid;
    char    from[16];   /* who put it: "" the system, "script", or an
                           add-on's id (2026-12-30, the dashboard label) */
} ap_ext_slot_t;

/** A slot that holds a value now: valid and not past its expiry. An expired
 *  slot is a free slot everywhere. */
bool ap_ext_live(const ap_ext_slot_t *s, int64_t now_us);

/** NULL when @p name is 1..AP_NAME_LEN-1 characters of [A-Za-z0-9_], else the
 *  sentence that says why not. */
const char *ap_ext_name_check(const char *name);

/** A script's ttl in seconds as microseconds: 0 is 0 (never), else clamped
 *  to 1..86400 s. */
int64_t ap_ext_ttl_us(uint32_t ttl_s);

/** Put @p name into @p t[n]. Returns the slot, or an AP_EXT_ERR_*. A system
 *  put takes over a live script slot of the name; a script put onto a live
 *  system slot is AP_EXT_ERR_OWNED. A script put of a new name while @p cap
 *  script values are live is AP_EXT_ERR_CAP. *out_changed: the value differs
 *  from the live one, or there was none (a value back after its expiry is
 *  changed). */
int ap_ext_table_put(ap_ext_slot_t *t, int n, int cap, const char *name,
                     const char *unit, double value, uint8_t owner,
                     int64_t ttl_us, int64_t now_us, bool *out_changed);

/** The live slot of @p name, or -1. */
int ap_ext_table_find(const ap_ext_slot_t *t, int n, const char *name,
                      int64_t now_us);

/** Free the live script slot of @p name: 0, AP_EXT_ERR_NOTFOUND, or
 *  AP_EXT_ERR_OWNED for a system name. */
int ap_ext_table_clear(ap_ext_slot_t *t, int n, const char *name,
                       int64_t now_us);
