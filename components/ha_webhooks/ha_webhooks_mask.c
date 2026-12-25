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
 *        caller that knows the id can check it with hw_url_names_id()
 *        (DELETE ?id=, hw_delete_verdict()). Pure string work: host
 *        tested.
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
   long it is (up to the path, query or fragment). An '@' after a '/' could
   end a password with a '/' in it (not allowed in an address, not refused
   either): the host is "(hidden)" then, so no part of a password shows. */
static const char *host_span(const char *url, size_t *len)
{
    static const char HIDDEN[] = "(hidden)";
    const char *p = strstr(url, "://");

    p = (p != NULL) ? p + 3 : url;

    size_t n = strcspn(p, "/?#");
    const char *at = memchr(p, '@', n);

    if (at == NULL && memchr(p + n, '@', strcspn(p + n, "?#")) != NULL)
    {
        *len = sizeof(HIDDEN) - 1;
        return HIDDEN;
    }

    if (at != NULL)
    {
        n -= (size_t)(at + 1 - p);
        p = at + 1;
    }

    *len = n;
    return p;
}

/* the path that follows the host (empty for a hidden host: it is unknown
   where the host ends then) */
static const char *path_of(const char *url, const char *host, size_t n)
{
    return (host >= url && host <= url + strlen(url)) ? host + n
                                                       : url + strlen(url);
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
    const char *path = path_of(url, host, n);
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
    const char *path = path_of(url, host, n);
    size_t plen = strcspn(path, "?#");
    size_t ilen = strlen(id);
    size_t want = sizeof(PATH) - 1 + ilen;

    return plen == want && strncmp(path, PATH, sizeof(PATH) - 1) == 0 &&
           strncmp(path + sizeof(PATH) - 1, id, ilen) == 0;
}

int hw_delete_verdict(const char *query, const char *url, const char *url2)
{
    if (query == NULL || query[0] == '\0')
    {
        return 0;
    }

    char id[HW_URL_LEN];
    int found = 0;

    for (const char *p = query; *p != '\0';)
    {
        size_t n = strcspn(p, "&");

        if (n >= 3 && strncmp(p, "id=", 3) == 0)
        {
            if (++found > 1 || n - 3 >= sizeof(id))
            {
                return -1;
            }

            memcpy(id, p + 3, n - 3);
            id[n - 3] = '\0';
        }
        else if (n == 2 && strncmp(p, "id", 2) == 0)
        {
            return -1; /* "id" without a value: never a plain clear */
        }

        p += n;
        p += (*p == '&') ? 1 : 0;
    }

    if (found != 1)
    {
        return -1;
    }

    return (hw_url_names_id(url, id) || hw_url_names_id(url2, id)) ? 1 : -1;
}

void hw_fail_words(const hw_fail_t *fails, int n, char *out, size_t cap)
{
    size_t at = 0;

    if (cap == 0)
    {
        return;
    }

    out[0] = '\0';

    for (int i = 0; i < n && at < cap; i++)
    {
        int w = snprintf(out + at, cap - at, "%s%s %s %s [%s]",
                         i ? ", " : "",
                         fails[i].slot == 2 ? "failover" : "main",
                         fails[i].host[0] ? fails[i].host : "(none)",
                         fails[i].reason, fails[i].code);

        if (w < 0)
        {
            break;
        }

        at += (size_t)w;
    }
}
