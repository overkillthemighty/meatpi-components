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
 *        (2026-12-28, the scan rows; 2026-12-30, the connection rows). Pure: the
 *        caller hands over who needs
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

typedef enum
{
    W_SCAN,                     /* scanners                                */
    W_CONN,                     /* any connection, lease or long           */
    W_LONG,                     /* long connections                        */
    W_NEED,                     /* scanners and connectors                 */
} who_t;

static bool is_who(const addon_bc_addon_t *a, who_t w)
{
    switch (w)
    {
        case W_SCAN: return a->scan;
        case W_CONN: return a->conn != ADDON_BLE_CONN_NONE;
        case W_LONG: return a->conn == ADDON_BLE_CONN_LONG;
        default:     return a->scan || a->conn != ADDON_BLE_CONN_NONE;
    }
}

static size_t count(const addon_bc_addon_t *a, size_t n, who_t w)
{
    size_t k = 0;

    for (size_t i = 0; i < n; i++)
    {
        k += is_who(&a[i], w) ? 1u : 0u;
    }

    return k;
}

/* the ids of the add-ons of kind @p w, "a, b and c" (@p last " and " or " or ") */
static void names(sbuf_t *b, const addon_bc_addon_t *a, size_t n, who_t w,
                  const char *last)
{
    size_t total = count(a, n, w);
    size_t k = 0;

    for (size_t i = 0; i < n; i++)
    {
        if (is_who(&a[i], w))
        {
            const char *sep = k == 0 ? "" : (k + 1 == total ? last : ", ");

            put(b, "%s%s", sep, a[i].id);
            k++;
        }
    }
}

/* the verb for @p k add-ons: @p one for one ("needs"), @p more for more */
static const char *verb(size_t k, const char *one, const char *more)
{
    return k == 1 ? one : more;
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
    size_t scanners = count(a, n, W_SCAN);
    size_t conns = count(a, n, W_CONN);
    size_t longs = count(a, n, W_LONG);
    addon_bc_finding_t *f;

    if (scanners == 0 && conns == 0)
    {
        return 0;                       /* nobody needs Bluetooth */
    }

    if (!env->ble_enabled && (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_NEED, " and ");
        put(&b, " %s Bluetooth, which is off (Bluetooth settings)",
            verb(count(a, n, W_NEED), "needs", "need"));
    }

    if (env->lean_profile && scanners != 0 &&
        (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_SCAN, " and ");
        put(&b, " %s the full Bluetooth RAM profile (Bluetooth settings), "
            "then a restart", verb(scanners, "needs", "need"));
    }

    if (env->lean_profile && conns != 0 &&
        (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_CONN, " and ");
        put(&b, " %s Bluetooth connections, which need the full Bluetooth RAM "
            "profile (Bluetooth settings), then a restart",
            verb(conns, "needs", "need"));
    }

    if (scanners > ADDON_BLE_SUBS_MAX &&
        (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        put(&b, "%u add-ons want to scan; %u can share it. Disable one of: ",
            (unsigned)scanners, (unsigned)ADDON_BLE_SUBS_MAX);
        names(&b, a, n, W_SCAN, " or ");
    }

    if (longs > ADDON_BLE_LINKS_MAX &&
        (f = add(out, max, &found, ADDON_BC_BLOCK)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        put(&b, "%u add-ons want a long Bluetooth connection; %u can be held. "
            "Disable one of: ", (unsigned)longs, (unsigned)ADDON_BLE_LINKS_MAX);
        names(&b, a, n, W_LONG, " or ");
    }

    /* a long connection holds one of the links for good; leases need one now
       and then (more than the links, with a long one among them) */
    if (longs != 0 && longs <= ADDON_BLE_LINKS_MAX && conns > longs &&
        conns > ADDON_BLE_LINKS_MAX && (f = add(out, max, &found, ADDON_BC_WARN)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_CONN, " and ");
        put(&b, " share %u Bluetooth connections with leases; a connect may be "
            "refused while the others are open", (unsigned)ADDON_BLE_LINKS_MAX);
    }

    if (env->ap_ble_exclusive && scanners != 0 &&
        (f = add(out, max, &found, ADDON_BC_INFO)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_SCAN, " and ");
        put(&b, " %s Bluetooth while someone is connected to the WiCAN's own "
            "Wi-Fi", verb(scanners, "stops hearing", "stop hearing"));
    }

    if (env->ap_ble_exclusive && conns != 0 &&
        (f = add(out, max, &found, ADDON_BC_INFO)) != NULL)
    {
        sbuf_t b = { f->text, sizeof(f->text), 0 };

        names(&b, a, n, W_CONN, " and ");
        put(&b, " %s Bluetooth connection while someone is connected to "
            "the WiCAN's own Wi-Fi", verb(conns, "loses its", "lose their"));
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
            a[k].conn = list[i].ble_conn;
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
