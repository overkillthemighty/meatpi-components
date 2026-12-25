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
 * @file ha_webhooks_mask.c
 * @brief The webhook address without its secret (2026-12-25). A webhook
 *        address ends in `/api/webhook/<id>`, and the id is the secret of
 *        the link: whoever has it can post into Home Assistant. The log,
 *        the console and `GET /api/webhook` name an address by its host
 *        only (which one is meant, local or remote, stays readable), and a
 *        caller that knows the id can check it with hw_url_names_id().
 *        Pure string work: host tested.
 */

#include <stdbool.h>
#include <stdio.h>
#include <string.h>

#include "ha_webhooks_private.h"

/* the id's last characters shown in a masked address, so two webhooks can
   be told apart; only for a last path part long enough to hide the rest */
#define HW_MASK_TAIL     4
#define HW_MASK_MIN_PART 16

/* where the host starts (after "scheme://" and any "user:pass@") and how
   long it is (up to the path, query or fragment) */
static const char *host_span(const char *url, size_t *len)
{
    const char *p = strstr(url, "://");

    p = (p != NULL) ? p + 3 : url;

    size_t n = strcspn(p, "/?#");
    const char *at = memchr(p, '@', n);

    if (at != NULL)
    {
        n -= (size_t)(at + 1 - p);
        p = at + 1;
    }

    *len = n;
    return p;
}

void hw_url_host(const char *url, char *out, size_t cap)
{
    size_t n = 0;
    const char *p = (url != NULL) ? host_span(url, &n) : "";

    if (cap == 0)
    {
        return;
    }

    if (n >= cap)
    {
        n = cap - 1;
    }

    memcpy(out, p, n);
    out[n] = '\0';
}

void hw_url_masked(const char *url, char *out, size_t cap)
{
    if (cap == 0)
    {
        return;
    }

    out[0] = '\0';

    if (url == NULL || url[0] == '\0')
    {
        return;
    }

    size_t n = 0;
    const char *host = host_span(url, &n);
    const char *sep = strstr(url, "://");
    int scheme = (sep != NULL) ? (int)(sep - url) : 0;
    const char *path = host + n;
    size_t plen = strcspn(path, "?#");
    const char *last = path + plen;

    while (last > path && last[-1] == '/')
    {
        last--;
    }

    const char *part = last;

    while (part > path && part[-1] != '/')
    {
        part--;
    }

    const char *tail = "";

    if ((size_t)(last - part) >= HW_MASK_MIN_PART)
    {
        tail = last - HW_MASK_TAIL;
    }

    snprintf(out, cap, "%.*s%s%.*s%s%.*s", scheme, url,
             scheme ? "://" : "", (int)n, host, plen ? "/\xE2\x80\xA6" : "",
             (int)(*tail ? HW_MASK_TAIL : 0), tail);
}

bool hw_url_names_id(const char *url, const char *id)
{
    static const char PATH[] = "/api/webhook/";

    if (url == NULL || id == NULL || id[0] == '\0' ||
        strpbrk(id, "/?#") != NULL)
    {
        return false;
    }

    size_t n = 0;
    const char *host = host_span(url, &n);
    const char *path = host + n;
    size_t plen = strcspn(path, "?#");
    size_t ilen = strlen(id);
    size_t want = sizeof(PATH) - 1 + ilen;

    return plen == want && strncmp(path, PATH, sizeof(PATH) - 1) == 0 &&
           strncmp(path + sizeof(PATH) - 1, id, ilen) == 0;
}
