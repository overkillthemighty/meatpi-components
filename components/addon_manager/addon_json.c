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
 * @file addon_json.c
 * @brief PURE: the small JSON scanner the manifest is read with. It
 *        allocates nothing (no cJSON on the add-on path: its small nodes
 *        would land in internal RAM). Host-tested through the manifest.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JS_DEPTH_MAX 8

void addon_js_ws(addon_js_t *j)
{
    while (j->p < j->end &&
           (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
    {
        j->p++;
    }
}

bool addon_js_eat(addon_js_t *j, char c)
{
    addon_js_ws(j);

    if (j->p < j->end && *j->p == c)
    {
        j->p++;
        return true;
    }

    return false;
}

static bool hex4(const char *p, unsigned *out)
{
    unsigned v = 0;

    for (int i = 0; i < 4; i++)
    {
        char c = p[i];

        v <<= 4;

        if (c >= '0' && c <= '9')
        {
            v |= (unsigned)(c - '0');
        }
        else if (c >= 'a' && c <= 'f')
        {
            v |= (unsigned)(c - 'a' + 10);
        }
        else if (c >= 'A' && c <= 'F')
        {
            v |= (unsigned)(c - 'A' + 10);
        }
        else
        {
            return false;
        }
    }

    *out = v;
    return true;
}

/**
 * A string into @p out (NULL: skipped). Escapes are decoded; a \u outside
 * ASCII becomes '?'. @p fit is false when it did not fit in @p cap.
 */
bool addon_js_string(addon_js_t *j, char *out, size_t cap, bool *fit)
{
    size_t n = 0;

    *fit = true;

    if (!addon_js_eat(j, '"'))
    {
        return false;
    }

    while (j->p < j->end)
    {
        char c = *j->p++;

        if (c == '"')
        {
            if (out != NULL && cap > 0)
            {
                out[(n < cap) ? n : cap - 1] = '\0';
            }

            return true;
        }

        if ((unsigned char)c < 0x20)
        {
            return false;
        }

        if (c == '\\')
        {
            if (j->p >= j->end)
            {
                return false;
            }

            char e = *j->p++;
            unsigned u = 0;

            switch (e)
            {
                case '"': case '\\': case '/': c = e; break;
                case 'b': c = '\b'; break;
                case 'f': c = '\f'; break;
                case 'n': c = '\n'; break;
                case 'r': c = '\r'; break;
                case 't': c = '\t'; break;
                case 'u':
                    if (j->end - j->p < 4 || !hex4(j->p, &u))
                    {
                        return false;
                    }

                    j->p += 4;
                    c = (u >= 0x20 && u < 0x7f) ? (char)u : '?';
                    break;
                default:
                    return false;
            }
        }

        if (out != NULL)
        {
            if (n + 1 < cap)
            {
                out[n] = c;
            }
            else
            {
                *fit = false;
            }
        }

        n++;
    }

    return false;
}

bool addon_js_number(addon_js_t *j, double *out)
{
    char buf[32];
    size_t n = 0;

    addon_js_ws(j);

    while (j->p < j->end && n + 1 < sizeof(buf) &&
           (strchr("+-.eE", *j->p) != NULL || (*j->p >= '0' && *j->p <= '9')))
    {
        buf[n++] = *j->p++;
    }

    buf[n] = '\0';

    if (n == 0)
    {
        return false;
    }

    char *endp = NULL;

    *out = strtod(buf, &endp);
    return endp == buf + n;
}

bool addon_js_literal(addon_js_t *j, const char *word)
{
    size_t len = strlen(word);

    addon_js_ws(j);

    if ((size_t)(j->end - j->p) >= len && memcmp(j->p, word, len) == 0)
    {
        j->p += len;
        return true;
    }

    return false;
}

static bool js_skip_container(addon_js_t *j, int depth, char close, bool keyed)
{
    if (depth >= JS_DEPTH_MAX)
    {
        j->too_deep = true;
        return false;
    }

    if (addon_js_eat(j, close))
    {
        return true;
    }

    do
    {
        bool fit;

        if (keyed && (!addon_js_string(j, NULL, 0, &fit) || !addon_js_eat(j, ':')))
        {
            return false;
        }

        if (!addon_js_skip(j, depth + 1))
        {
            return false;
        }
    } while (addon_js_eat(j, ','));

    return addon_js_eat(j, close);
}

bool addon_js_skip(addon_js_t *j, int depth)
{
    bool fit;
    double d;

    addon_js_ws(j);

    if (j->p >= j->end)
    {
        return false;
    }

    switch (*j->p)
    {
        case '"': return addon_js_string(j, NULL, 0, &fit);
        case '{': j->p++; return js_skip_container(j, depth, '}', true);
        case '[': j->p++; return js_skip_container(j, depth, ']', false);
        case 't': return addon_js_literal(j, "true");
        case 'f': return addon_js_literal(j, "false");
        case 'n': return addon_js_literal(j, "null");
        default: return addon_js_number(j, &d);
    }
}

esp_err_t addon_js_refuse(addon_js_t *j, const char *sentence)
{
    if (j->err != NULL && j->err_len > 0)
    {
        snprintf(j->err, j->err_len, "%s", sentence);
    }

    return ESP_ERR_INVALID_ARG;
}

esp_err_t addon_js_malformed(addon_js_t *j)
{
    if (j->too_deep)
    {
        (void)addon_js_refuse(j, "manifest.json is nested too deep");
        return ESP_ERR_INVALID_SIZE;
    }

    return addon_js_refuse(j, "manifest.json is not valid JSON");
}

/** A string field; refuses one that is not a text or does not fit. */
esp_err_t addon_js_field_string(addon_js_t *j, char *out, size_t cap,
                                const char *too_long)
{
    bool fit;

    addon_js_ws(j);

    if (j->p >= j->end || *j->p != '"')
    {
        return addon_js_refuse(j, too_long); /* not a text */
    }

    if (!addon_js_string(j, out, cap, &fit))
    {
        return addon_js_malformed(j);
    }

    return fit ? ESP_OK : addon_js_refuse(j, too_long);
}
