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
 * @file addon_publish_core.c
 * @brief PURE: the rules of `publish` (2026-12-29): the ttl_s and unit
 *        checks, the refusal sentences, and the list of names an add-on has
 *        published (cleared when it stops). Host-tested.
 */
#include "addon_publish.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

bool addon_pub_ttl(double v, uint32_t *out)
{
    if (!isfinite(v) || v != floor(v) || v < ADDON_PUB_TTL_MIN ||
        v > ADDON_PUB_TTL_MAX)
    {
        return false;
    }

    *out = (uint32_t)v;
    return true;
}

bool addon_pub_unit_ok(const char *unit)
{
    return unit == NULL || strlen(unit) <= ADDON_PUB_UNIT_MAX;
}

void addon_pub_refusal(esp_err_t err, const char *name, char *out,
                       size_t len)
{
    const char *why;

    switch (err)
    {
        case ESP_ERR_INVALID_ARG:
            why = "the name must be 1 to 31 of A-Z, a-z, 0-9 and _ "
                  "(or the value is not a number)";
            break;

        case ESP_ERR_INVALID_STATE:
            why = "that name is an AutoPID parameter or a value of the "
                  "firmware";
            break;

        case ESP_ERR_NO_MEM:
            why = "the shared value limit is reached (setting "
                  "script_values_max, section autopid)";
            break;

        default:
            why = "the value was not taken";
            break;
    }

    snprintf(out, len, "publish %.31s: %s", name, why);
}

static int find(const addon_pub_t *p, const char *name)
{
    for (uint8_t i = 0; i < p->n; i++)
    {
        if (strcmp(p->name[i], name) == 0)
        {
            return i;
        }
    }

    return -1;
}

bool addon_pub_has(const addon_pub_t *p, const char *name)
{
    return find(p, name) >= 0;
}

static void remove_at(addon_pub_t *p, int i)
{
    memmove(p->name[i], p->name[i + 1],
            (size_t)(p->n - i - 1) * ADDON_PUB_NAME_LEN);
    p->n--;
}

void addon_pub_note(addon_pub_t *p, const char *name, addon_pub_live_fn live,
                    addon_pub_clear_fn dropped)
{
    if (find(p, name) >= 0 || strlen(name) >= ADDON_PUB_NAME_LEN)
    {
        return;
    }

    if (p->n >= ADDON_PUB_NAMES_MAX && live != NULL)
    {
        for (int i = p->n - 1; i >= 0; i--)
        {
            if (!live(p->name[i]))
            {
                remove_at(p, i);
            }
        }
    }

    if (p->n >= ADDON_PUB_NAMES_MAX)
    {
        /* 2026-12-30: still live: its value goes with its place in the list */
        if (dropped != NULL)
        {
            (void)dropped(p->name[0]);
        }

        remove_at(p, 0);
    }

    snprintf(p->name[p->n++], ADDON_PUB_NAME_LEN, "%s", name);
}

void addon_pub_unpublish_refusal(const char *name, char *out, size_t len)
{
    snprintf(out, len, "unpublish %.31s: not published by this add-on", name);
}

bool addon_pub_unpublish_refused(addon_pub_t *p, int64_t now_ms,
                                 const char *name, char *out, size_t len)
{
    if (p->unpub_said && now_ms - p->unpub_ms < ADDON_PUB_REPORT_MS)
    {
        p->unpub_held++;
        return false;
    }

    addon_pub_unpublish_refusal(name, out, len);

    if (p->unpub_held > 0)
    {
        size_t n = strlen(out);

        snprintf(out + n, len - n, " (%u more since the last line)",
                 (unsigned)p->unpub_held);
    }

    p->unpub_held = 0;
    p->unpub_said = true;
    p->unpub_ms = now_ms;
    return true;
}

bool addon_pub_over_rate(addon_pub_t *p, int64_t now_ms, const char *what,
                         char *out, size_t len)
{
    p->dropped++;
    p->unreported++;

    if (p->reported && now_ms - p->reported_ms < ADDON_PUB_REPORT_MS)
    {
        return false;
    }

    snprintf(out, len, "%s: %u %s over the rate (10 a second) dropped",
             what, (unsigned)p->unreported, p->unreported == 1 ? "call" : "calls");
    p->unreported = 0;
    p->reported = true;
    p->reported_ms = now_ms;
    return true;
}

bool addon_pub_forget(addon_pub_t *p, const char *name)
{
    int i = find(p, name);

    if (i < 0)
    {
        return false;
    }

    remove_at(p, i);
    return true;
}

unsigned addon_pub_clear_all(addon_pub_t *p, addon_pub_clear_fn clear)
{
    unsigned n = p->n;

    for (uint8_t i = 0; i < p->n; i++)
    {
        (void)clear(p->name[i]);
    }

    p->n = 0;
    return n;
}
