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
 * @file ha_webhooks_reduced.c
 * @brief PURE (2026-12-24): the decisions of "reduced pushes on chosen
 *        networks". A device on a metered uplink (the ESPNetLink dongle's
 *        Wi-Fi, a phone hotspot, a USB network adapter) sends only the values
 *        named in `reduced_keys`, every `reduced_interval_s`; the logger
 *        keeps everything and Home Assistant's catch-up fills in the rest.
 *        Here: a list match (the way `networks` matches), whether pushes are
 *        reduced, which interval applies, what leaving reduced mode forces
 *        (one full resync) and the body's `snapshot` / `partial` markers.
 *        Host-tested; the radio and USB state is read in
 *        ha_webhooks_reduced_net.c.
 */
#include <string.h>

#include "ha_webhooks_private.h"

/* the entry [*a, *b) of a comma separated list, blanks trimmed */
static const char *next_entry(const char *p, const char **a, const char **b)
{
    const char *end = strchr(p, ',');
    const char *stop = (end != NULL) ? end : p + strlen(p);

    *a = p;
    *b = stop;

    while (*a < *b && **a == ' ')
    {
        (*a)++;
    }

    while (*b > *a && (*b)[-1] == ' ')
    {
        (*b)--;
    }

    return (end != NULL) ? end + 1 : stop;
}

bool hw_list_has(const char *list, const char *name)
{
    if (list == NULL || name == NULL || name[0] == '\0')
    {
        return false;
    }

    size_t want = strlen(name);
    const char *p = list;

    while (*p != '\0')
    {
        const char *a;
        const char *b;

        p = next_entry(p, &a, &b);

        if ((size_t)(b - a) == want && memcmp(a, name, want) == 0)
        {
            return true;
        }
    }

    return false;
}

bool hw_list_any(const char *list)
{
    const char *p = list;

    while (p != NULL && *p != '\0')
    {
        const char *a;
        const char *b;

        p = next_entry(p, &a, &b);

        if (b > a)
        {
            return true;
        }
    }

    return false;
}

bool hw_reduced_decide(const char *list, bool on_listed_wifi, bool usb_uplink)
{
    if (!hw_list_any(list))
    {
        return false; /* feature off */
    }

    return on_listed_wifi || (usb_uplink && hw_list_has(list, "usb"));
}

uint32_t hw_reduced_interval(bool reduced, uint32_t interval_s,
                             uint32_t reduced_s)
{
    if (!reduced)
    {
        return interval_s;
    }

    if (reduced_s < HW_REDUCED_MIN_S)
    {
        return HW_REDUCED_MIN_S;
    }

    return reduced_s > HW_REDUCED_MAX_S ? HW_REDUCED_MAX_S : reduced_s;
}

hw_red_move_t hw_reduced_step(bool *was, bool now)
{
    hw_red_move_t move = HW_RED_NONE;

    if (now && !*was)
    {
        move = HW_RED_ENTERED;
    }
    else if (!now && *was)
    {
        move = HW_RED_LEFT;
    }

    *was = now;
    return move;
}

bool hw_reduced_forces_resync(hw_red_move_t move)
{
    /* in: the diff caches are stale for the first full build (a sleep entry
       push); out: Home Assistant drops its stale marks */
    return move != HW_RED_NONE;
}

uint32_t hw_hash32(const char *text)
{
    uint32_t h = 2166136261u; /* FNV-1a */

    for (const char *p = text; p != NULL && *p != '\0'; p++)
    {
        h = (h ^ (uint8_t)*p) * 16777619u;
    }

    return h;
}

bool hw_config_due(bool asked, uint32_t hash, uint32_t last_hash)
{
    return asked || hash != last_hash;
}

bool hw_config_settled(hw_section_t outcome)
{
    /* built, or none to send (no profile); a failed load is tried again */
    return outcome == HW_SECTION_BUILT || outcome == HW_SECTION_ABSENT;
}

bool hw_config_keys_changed(const hw_config_t *a, const hw_config_t *b)
{
    return strcmp(a->reduced_keys, b->reduced_keys) != 0;
}

void hw_push_markers(bool reduced, bool whole, uint32_t reduced_s,
                     bool *snapshot, bool *partial, uint32_t *next_s)
{
    *partial = reduced;
    *snapshot = !reduced && whole;
    *next_s = reduced ? reduced_s : 0;
}

bool hw_usb_uplink(bool eth_up, const char *default_ifkey)
{
    /* the link is up and it holds the default route (the only one, or
       prefer_usb_route over a connected station) */
    return eth_up && default_ifkey != NULL && default_ifkey[0] == 'u' &&
           default_ifkey[1] >= '0' && default_ifkey[1] <= '9' &&
           default_ifkey[2] == '\0';
}

bool hw_reduced_applies(bool reduced, bool flush)
{
    return reduced && !flush;
}

bool hw_resync_taken(bool pending, bool reduced)
{
    return pending && !reduced;
}
