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
 * @file addon_ble_check.c
 * @brief The combination check of the add-ons' declared Bluetooth needs
 *        (2026-12-28, the scan rows). Pure: the caller hands over who needs
 *        what and the Bluetooth settings; the numbers it says (4 scanners)
 *        are the firmware's own constants, so the check and the runtime
 *        agree.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include "addon_ble.h"

typedef struct
{
    char  *p;
    size_t cap;
    size_t len;
} sbuf_t;

static void put(sbuf_t *b, const char *fmt, ...) __attribute__((format(printf, 2, 3)));

static void put(sbuf_t *b, const char *fmt, ...)
{
    va_list ap;

    if (b->len + 1 >= b->cap)
    {
        return;
    }

    va_start(ap, fmt);

    int w = vsnprintf(b->p + b->len, b->cap - b->len, fmt, ap);

    va_end(ap);

    if (w > 0)
    {
        b->len += ((size_t)w < b->cap - b->len) ? (size_t)w : b->cap - b->len - 1;
    }
}

/* the ids of the add-ons that scan, "a, b, c" */
static void names(sbuf_t *b, const addon_bc_addon_t *a, size_t n)
{
    bool first = true;

    for (size_t i = 0; i < n; i++)
    {
        if (a[i].scan)
        {
            put(b, "%s%s", first ? "" : ", ", a[i].id);
            first = false;
        }
    }
}

static addon_bc_finding_t *add(addon_bc_finding_t *out, size_t max, size_t *n,
                               addon_bc_level_t level)
{
    if (*n >= max)
    {
        return NULL;
    }

    addon_bc_finding_t *f = &out[(*n)++];

    f->level = level;
    f->text[0] = '\0';
    return f;
}

size_t addon_ble_check(const addon_bc_addon_t *a, size_t n,
                       const addon_bc_env_t *env, addon_bc_finding_t *out,
                       size_t max)
{
    size_t found = 0;
    size_t scanners = 0;
    addon_bc_finding_t *f;

    for (size_t i = 0; i < n; i++)
    {
        scanners += a[i].scan ? 1u : 0u;
    }

    if (scanners == 0)
    {
        return 0;                       /* nobody needs Bluetooth */
    }

    if (!env->ble_enabled && (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n);
        put(&b, " need Bluetooth, which is off (Bluetooth settings)");
    }

    if (env->lean_profile && (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n);
        put(&b, " need the full Bluetooth RAM profile (Bluetooth settings), "
            "then a restart");
    }

    if (scanners > ADDON_BLE_SUBS_MAX &&
        (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        put(&b, "%u add-ons want to scan; %u can share it. Disable one of: ",
            (unsigned)scanners, (unsigned)ADDON_BLE_SUBS_MAX);
        names(&b, a, n);
    }

    if (env->ap_ble_exclusive && (f = add(out, max, &found, ADDON_BC_INFO)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n);
        put(&b, " stop hearing Bluetooth while someone is connected to the "
            "WiCAN's own Wi-Fi");
    }

    return found;
}

static bool state_counts(addon_state_t s)
{
    /* installed and enabled: not refused, not off, not uninstalled */
    return s != ADDON_STATE_INVALID && s != ADDON_STATE_DISABLED &&
           s != ADDON_STATE_REMOVED;
}

size_t addon_ble_check_infos(const addon_info_t *list, size_t n,
                             const addon_bc_env_t *env, addon_bc_finding_t *out,
                             size_t max)
{
    addon_bc_addon_t a[ADDON_MAX];
    size_t k = 0;

    for (size_t i = 0; i < n && k < ADDON_MAX; i++)
    {
        if (state_counts(list[i].state))
        {
            memcpy(a[k].id, list[i].id, sizeof(a[k].id));
            a[k].scan = list[i].ble_scans;
            k++;
        }
    }

    return addon_ble_check(a, k, env, out, max);
}

const char *addon_bc_level_name(addon_bc_level_t level)
{
    switch (level)
    {
        case ADDON_BC_BLOCK: return "block";
        case ADDON_BC_WARN:  return "warn";
        default:             return "info";
    }
}
