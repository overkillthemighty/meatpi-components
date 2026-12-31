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
 * @file addon_update_core.c
 * @brief PURE (2026-12-30, host-tested): the version grammar and order and
 *        the channel words (fw_update's, copied), the source rule (an own
 *        address or the firmware updater's), the address of the list, how a
 *        check ended, the permission-name sets and the HA summary text.
 *        The list's parse and the selection are in addon_update_list.c.
 */
#include "addon_update_core.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* ---- numbers ------------------------------------------------------------------ */

/** Read decimal digits into @p out (< 65536), no leading zero before another
 *  digit. Returns the characters consumed, 0 = none. */
static size_t read_num(const char *s, uint16_t *out)
{
    size_t n = 0;
    uint32_t v = 0;

    while (isdigit((unsigned char)s[n]))
    {
        v = v * 10U + (uint32_t)(s[n] - '0');

        if (v > 65535U)
        {
            return 0;
        }

        n++;
    }

    if (n == 0 || (n > 1 && s[0] == '0'))
    {
        return 0;
    }

    *out = (uint16_t)v;
    return n;
}

bool adu_version_parse(const char *s, adu_version_t *out)
{
    adu_version_t v = { 0 };
    size_t n;

    if (s == NULL || out == NULL)
    {
        return false;
    }

    n = read_num(s, &v.major);

    if (n == 0 || s[n] != '.')
    {
        return false;
    }

    s += n + 1;
    n = read_num(s, &v.minor);

    if (n == 0 || s[n] != '.')
    {
        return false;
    }

    s += n + 1;
    n = read_num(s, &v.patch);

    if (n == 0)
    {
        return false;
    }

    s += n;

    if (*s == '-')
    {
        s++;

        if (strncmp(s, "alfa.", 5) == 0)
        {
            v.pre = ADU_PRE_ALFA;
        }
        else if (strncmp(s, "beta.", 5) == 0)
        {
            v.pre = ADU_PRE_BETA;
        }
        else
        {
            return false;
        }

        s += 5;
        n = read_num(s, &v.pre_n);

        if (n == 0)
        {
            return false;
        }

        s += n;
    }

    if (*s != '\0')
    {
        return false;
    }

    *out = v;
    return true;
}

int adu_version_cmp(const adu_version_t *a, const adu_version_t *b)
{
    if (a->major != b->major)
    {
        return (a->major < b->major) ? -1 : 1;
    }

    if (a->minor != b->minor)
    {
        return (a->minor < b->minor) ? -1 : 1;
    }

    if (a->patch != b->patch)
    {
        return (a->patch < b->patch) ? -1 : 1;
    }

    /* a release is greater than any prerelease of the same number */
    if ((a->pre == ADU_PRE_NONE) != (b->pre == ADU_PRE_NONE))
    {
        return (a->pre == ADU_PRE_NONE) ? 1 : -1;
    }

    if (a->pre != b->pre)
    {
        return (a->pre < b->pre) ? -1 : 1; /* alfa (1) below beta (2) */
    }

    if (a->pre_n != b->pre_n)
    {
        return (a->pre_n < b->pre_n) ? -1 : 1;
    }

    return 0;
}

/* ---- channels ------------------------------------------------------------------- */

int adu_channel_from_str(const char *s)
{
    if (s == NULL)
    {
        return -1;
    }

    if (strcmp(s, "stable") == 0)
    {
        return (int)ADU_CH_STABLE;
    }

    if (strcmp(s, "beta") == 0)
    {
        return (int)ADU_CH_BETA;
    }

    if (strcmp(s, "alfa") == 0)
    {
        return (int)ADU_CH_ALFA;
    }

    return -1;
}

const char *adu_channel_str(uint8_t ch)
{
    switch (ch)
    {
        case ADU_CH_STABLE: return "stable";
        case ADU_CH_BETA:   return "beta";
        case ADU_CH_ALFA:   return "alfa";
        default:            return "?";
    }
}

bool adu_channel_visible(uint8_t device_channel, uint8_t release_channel)
{
    return release_channel <= device_channel;
}

/* ---- URLs ------------------------------------------------------------------------ */

bool adu_base_url_valid(const char *base_url, bool *is_http)
{
    size_t n;
    bool http;

    if (base_url == NULL)
    {
        return false;
    }

    n = strlen(base_url);

    if (strncmp(base_url, "https://", 8) == 0)
    {
        http = false;
    }
    else if (strncmp(base_url, "http://", 7) == 0)
    {
        http = true;
    }
    else
    {
        return false;
    }

    if (n < (http ? 9U : 10U) || base_url[n - 1] != '/' || n >= ADU_BASE_URL_LEN)
    {
        return false; /* no host, no trailing slash, or longer than a setting */
    }

    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)base_url[i];

        if (c <= 0x20U || c >= 0x7FU || c == '"' || c == '\\')
        {
            return false;
        }
    }

    if (is_http != NULL)
    {
        *is_http = http;
    }

    return true;
}

bool adu_url_is_https(const char *url)
{
    return url != NULL && strncmp(url, "https://", 8) == 0 && url[8] != '\0' &&
           url[8] != '/';
}

bool adu_list_url(const char *base_url, const char *device_type, char *out,
                  size_t cap)
{
    int n;

    if (base_url == NULL || base_url[0] == '\0' || device_type == NULL ||
        device_type[0] == '\0' || out == NULL || cap == 0)
    {
        return false;
    }

    n = snprintf(out, cap, "%s%s/addons/manifest.json", base_url, device_type);
    return n > 0 && (size_t)n < cap;
}

void adu_notes_url(const char *base_url, const char *notes, char *out,
                   size_t cap)
{
    if (out == NULL || cap == 0)
    {
        return;
    }

    out[0] = '\0';

    if (notes == NULL || notes[0] == '\0')
    {
        return;
    }

    if (adu_url_is_https(notes))
    {
        snprintf(out, cap, "%s", notes);
        return;
    }

    if (base_url == NULL || base_url[0] == '\0')
    {
        return;
    }

    while (*notes == '/')
    {
        notes++;
    }

    if (snprintf(out, cap, "%s%s", base_url, notes) >= (int)cap)
    {
        out[0] = '\0';  /* a cut address would lead nowhere */
    }
}

/* ---- the source ------------------------------------------------------------------ */

void adu_source_resolve(const char *own_base, const char *own_cert,
                        int own_channel, const adu_fw_source_t *fw,
                        adu_source_t *out)
{
    memset(out, 0, sizeof(*out));
    out->channel = ADU_CH_STABLE;
    out->channel_from = ADU_FROM_DEFAULT;

    if (own_base != NULL && own_base[0] != '\0')
    {
        /* its own address brings its own certificate set (maybe none) */
        snprintf(out->base_url, sizeof(out->base_url), "%s", own_base);
        snprintf(out->cert_set, sizeof(out->cert_set), "%s",
                 (own_cert != NULL) ? own_cert : "");
        out->have = true;
    }
    else if (fw != NULL && fw->base_url[0] != '\0')
    {
        snprintf(out->base_url, sizeof(out->base_url), "%s", fw->base_url);
        snprintf(out->cert_set, sizeof(out->cert_set), "%s", fw->cert_set);
        out->have = true;
    }

    if (out->have)
    {
        bool http = false;

        if (adu_base_url_valid(out->base_url, &http))
        {
            out->base_is_http = http;
        }
        else
        {
            /* a base nobody can ask over: no address */
            memset(out->base_url, 0, sizeof(out->base_url));
            memset(out->cert_set, 0, sizeof(out->cert_set));
            out->have = false;
        }
    }

    if (own_channel >= (int)ADU_CH_STABLE && own_channel <= (int)ADU_CH_ALFA)
    {
        out->channel = (uint8_t)own_channel;
        out->channel_from = ADU_FROM_OWN;
    }
    else if (fw != NULL && adu_channel_from_str(fw->channel) >= 0)
    {
        out->channel = (uint8_t)adu_channel_from_str(fw->channel);
        out->channel_from = ADU_FROM_FIRMWARE;
    }
}

/* ---- how a check ended ------------------------------------------------------------ */

const char *adu_list_state_str(adu_list_state_t s)
{
    switch (s)
    {
        case ADU_LIST_OK:        return "ok";
        case ADU_LIST_NO_LIST:   return "no_list";
        case ADU_LIST_ERROR:     return "error";
        case ADU_LIST_NOT_HTTPS: return "not_https";
        default:                 return "never";
    }
}

void adu_outcome_from_fetch(const char *code, adu_outcome_t *out)
{
    memset(out, 0, sizeof(*out));

    if (code == NULL || code[0] == '\0')
    {
        out->ok = true;
        out->state = ADU_LIST_OK;
    }
    else if (strcmp(code, "not_found") == 0)
    {
        /* 404: the repository carries no add-on list. Not a failure */
        out->ok = true;
        out->state = ADU_LIST_NO_LIST;
    }
    else if (strcmp(code, "not_https") == 0)
    {
        out->state = ADU_LIST_NOT_HTTPS;
        snprintf(out->error, sizeof(out->error), "not_https");
    }
    else
    {
        out->state = ADU_LIST_ERROR;
        snprintf(out->error, sizeof(out->error), "%s", code);
    }
}

/* ---- permission-name sets ----------------------------------------------------------- */

/** Whether every name of @p a is a name of @p b. */
static bool names_within(const char *a, const char *b)
{
    while (*a != '\0')
    {
        size_t n = strcspn(a, ",");
        bool found = false;
        const char *p = b;

        while (*p != '\0')
        {
            size_t m = strcspn(p, ",");

            if (m == n && strncmp(p, a, n) == 0)
            {
                found = true;
                break;
            }

            p += m + ((p[m] == ',') ? 1 : 0);
        }

        if (!found && n > 0)
        {
            return false;
        }

        a += n + ((a[n] == ',') ? 1 : 0);
    }

    return true;
}

bool adu_names_same_set(const char *a, const char *b)
{
    if (a == NULL || b == NULL)
    {
        return false;
    }

    return names_within(a, b) && names_within(b, a);
}

/* ---- the HA summary --------------------------------------------------------------------- */

static size_t digits_of(size_t v)
{
    size_t d = 1;

    while (v >= 10U)
    {
        v /= 10U;
        d++;
    }

    return d;
}

void adu_ha_names(const char *const *ids, const char *const *versions, size_t n,
                  char *out, size_t cap)
{
    size_t at = 0;

    if (out == NULL || cap == 0)
    {
        return;
    }

    out[0] = '\0';

    for (size_t i = 0; i < n; i++)
    {
        size_t entry = strlen(ids[i]) + 1U + strlen(versions[i]);
        size_t need = entry + ((i > 0) ? 2U : 0U);
        size_t left = n - i - 1U;
        size_t suffix = (left > 0) ? 4U + digits_of(left) - 1U : 0U; /* ", +N" */

        if (at + need + suffix + 1U > cap)
        {
            /* cut here: say how many are left out (this one included) */
            size_t out_n = n - i;

            snprintf(out + at, cap - at, "%s+%u", (i > 0) ? ", " : "",
                     (unsigned)out_n);
            return;
        }

        at += (size_t)snprintf(out + at, cap - at, "%s%s %s", (i > 0) ? ", " : "",
                               ids[i], versions[i]);
    }
}
