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
 * @file addon_manifest.c
 * @brief PURE: manifest.json read into addon_manifest_t, with a small
 *        JSON scanner that allocates nothing (no cJSON on the add-on
 *        path: its small nodes would land in internal RAM). Host-tested.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define JS_DEPTH_MAX 8

typedef struct
{
    const char *p;
    const char *end;
    char       *err;
    size_t      err_len;
    bool        too_deep;
} js_t;

static void ws(js_t *j)
{
    while (j->p < j->end &&
           (*j->p == ' ' || *j->p == '\t' || *j->p == '\n' || *j->p == '\r'))
    {
        j->p++;
    }
}

static bool eat(js_t *j, char c)
{
    ws(j);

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
static bool js_string(js_t *j, char *out, size_t cap, bool *fit)
{
    size_t n = 0;

    *fit = true;

    if (!eat(j, '"'))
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

static bool js_number(js_t *j, double *out)
{
    char buf[32];
    size_t n = 0;

    ws(j);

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

static bool js_literal(js_t *j, const char *word)
{
    size_t len = strlen(word);

    ws(j);

    if ((size_t)(j->end - j->p) >= len && memcmp(j->p, word, len) == 0)
    {
        j->p += len;
        return true;
    }

    return false;
}

static bool js_skip(js_t *j, int depth);

static bool js_skip_container(js_t *j, int depth, char close, bool keyed)
{
    if (depth >= JS_DEPTH_MAX)
    {
        j->too_deep = true;
        return false;
    }

    if (eat(j, close))
    {
        return true;
    }

    do
    {
        bool fit;

        if (keyed && (!js_string(j, NULL, 0, &fit) || !eat(j, ':')))
        {
            return false;
        }

        if (!js_skip(j, depth + 1))
        {
            return false;
        }
    } while (eat(j, ','));

    return eat(j, close);
}

static bool js_skip(js_t *j, int depth)
{
    bool fit;
    double d;

    ws(j);

    if (j->p >= j->end)
    {
        return false;
    }

    switch (*j->p)
    {
        case '"': return js_string(j, NULL, 0, &fit);
        case '{': j->p++; return js_skip_container(j, depth, '}', true);
        case '[': j->p++; return js_skip_container(j, depth, ']', false);
        case 't': return js_literal(j, "true");
        case 'f': return js_literal(j, "false");
        case 'n': return js_literal(j, "null");
        default: return js_number(j, &d);
    }
}

static esp_err_t refuse(js_t *j, const char *sentence)
{
    if (j->err != NULL && j->err_len > 0)
    {
        snprintf(j->err, j->err_len, "%s", sentence);
    }

    return ESP_ERR_INVALID_ARG;
}

static esp_err_t malformed(js_t *j)
{
    if (j->too_deep)
    {
        (void)refuse(j, "manifest.json is nested too deep");
        return ESP_ERR_INVALID_SIZE;
    }

    return refuse(j, "manifest.json is not valid JSON");
}

/** A string field; refuses one that is not a text or does not fit. */
static esp_err_t field_string(js_t *j, char *out, size_t cap,
                              const char *too_long)
{
    bool fit;

    ws(j);

    if (j->p >= j->end || *j->p != '"')
    {
        return refuse(j, too_long); /* not a text */
    }

    if (!js_string(j, out, cap, &fit))
    {
        return malformed(j);
    }

    return fit ? ESP_OK : refuse(j, too_long);
}

static esp_err_t parse_resources(js_t *j, addon_manifest_t *m)
{
    if (!eat(j, '{'))
    {
        return refuse(j, "resources must be an object");
    }

    if (eat(j, '}'))
    {
        return ESP_OK;
    }

    do
    {
        char key[16];
        bool fit;
        double d;

        if (!js_string(j, key, sizeof(key), &fit) || !eat(j, ':'))
        {
            return malformed(j);
        }

        if (fit && strcmp(key, "psram_kb") == 0)
        {
            if (!js_number(j, &d) || d < ADDON_PSRAM_KB_MIN ||
                d > ADDON_PSRAM_KB_MAX || d != (double)(uint32_t)d)
            {
                return refuse(j, "psram_kb must be a whole number from 16 "
                              "to 1024");
            }

            m->psram_kb = (uint32_t)d;
        }
        else if (fit && strcmp(key, "internal_kb") == 0)
        {
            if (!js_number(j, &d) || d != 0.0)
            {
                return refuse(j, "internal_kb must be 0: an add-on gets no "
                              "internal RAM");
            }
        }
        else if (fit && strcmp(key, "cpu") == 0)
        {
            char cls[8];

            if (!js_string(j, cls, sizeof(cls), &fit) || !fit ||
                (strcmp(cls, "low") != 0 && strcmp(cls, "normal") != 0))
            {
                return refuse(j, "cpu must be \"low\" or \"normal\"");
            }

            m->cpu = (cls[0] == 'n') ? ADDON_CPU_NORMAL : ADDON_CPU_LOW;
        }
        else if (!js_skip(j, 2))
        {
            return malformed(j);
        }
    } while (eat(j, ','));

    return eat(j, '}') ? ESP_OK : malformed(j);
}

static esp_err_t parse_permissions(js_t *j, addon_manifest_t *m)
{
    if (!eat(j, '['))
    {
        return refuse(j, "permissions must be a list of names");
    }

    if (eat(j, ']'))
    {
        return ESP_OK;
    }

    do
    {
        char perm[32];
        bool fit;

        if (!js_string(j, perm, sizeof(perm), &fit) || !fit || perm[0] == 0)
        {
            return refuse(j, "permissions must be a list of names");
        }

        if (m->n_permissions == UINT8_MAX)
        {
            return refuse(j, "permissions has too many names");
        }

        m->n_permissions++;
    } while (eat(j, ','));

    return eat(j, ']') ? ESP_OK : malformed(j);
}

static esp_err_t parse_key(js_t *j, const char *key, addon_manifest_t *m)
{
    if (strcmp(key, "id") == 0)
    {
        return field_string(j, m->id, sizeof(m->id),
                            "the id must be 1 to 15 of a-z, 0-9 and _");
    }

    if (strcmp(key, "version") == 0)
    {
        return field_string(j, m->version, sizeof(m->version),
                            "the version must be a text of 1 to 15 "
                            "characters");
    }

    if (strcmp(key, "name") == 0)
    {
        return field_string(j, m->name, sizeof(m->name),
                            "the name must be a text of 31 characters at "
                            "most");
    }

    if (strcmp(key, "main") == 0)
    {
        return field_string(j, m->main, sizeof(m->main),
                            "main must be a file name ending in .be");
    }

    if (strcmp(key, "firmware") == 0)
    {
        return field_string(j, m->firmware, sizeof(m->firmware),
                            "firmware must be a text of 23 characters at "
                            "most");
    }

    if (strcmp(key, "resources") == 0)
    {
        return parse_resources(j, m);
    }

    if (strcmp(key, "permissions") == 0)
    {
        return parse_permissions(j, m);
    }

    return js_skip(j, 1) ? ESP_OK : malformed(j);
}

static esp_err_t check(js_t *j, addon_manifest_t *m)
{
    if (m->id[0] == '\0')
    {
        return refuse(j, "the id is missing");
    }

    if (!addon_id_ok(m->id))
    {
        return refuse(j, "the id must be 1 to 15 of a-z, 0-9 and _");
    }

    if (m->version[0] == '\0')
    {
        return refuse(j, "the version is missing");
    }

    if (!addon_file_name_ok(m->main))
    {
        return refuse(j, "main must be a file name ending in .be");
    }

    return ESP_OK;
}

esp_err_t addon_manifest_parse(const char *json, size_t len,
                               addon_manifest_t *out, char *err,
                               size_t err_len)
{
    js_t j = { json, json + len, err, err_len, false };

    if (err != NULL && err_len > 0)
    {
        err[0] = '\0';
    }

    if (json == NULL || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(out, 0, sizeof(*out));
    snprintf(out->main, sizeof(out->main), "main.be");
    out->psram_kb = ADDON_PSRAM_KB_DEFAULT;
    out->cpu = ADDON_CPU_LOW;

    if (len > ADDON_MANIFEST_MAX)
    {
        (void)refuse(&j, "manifest.json is larger than 4 KB");
        return ESP_ERR_INVALID_SIZE;
    }

    if (!eat(&j, '{'))
    {
        return refuse(&j, "manifest.json is not a JSON object");
    }

    if (!eat(&j, '}'))
    {
        do
        {
            char key[16];
            bool fit;

            if (!js_string(&j, key, sizeof(key), &fit) || !eat(&j, ':'))
            {
                return malformed(&j);
            }

            esp_err_t e = fit ? parse_key(&j, key, out)
                              : (js_skip(&j, 1) ? ESP_OK : malformed(&j));

            if (e != ESP_OK)
            {
                return e;
            }
        } while (eat(&j, ','));

        if (!eat(&j, '}'))
        {
            return malformed(&j);
        }
    }

    ws(&j);

    if (j.p != j.end)
    {
        return refuse(&j, "manifest.json has text after its object");
    }

    return check(&j, out);
}

bool addon_id_ok(const char *id)
{
    size_t n = 0;

    for (; id != NULL && id[n] != '\0'; n++)
    {
        char c = id[n];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'))
        {
            return false;
        }
    }

    return n >= 1 && n < ADDON_ID_LEN;
}

bool addon_file_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n < 4 || n >= ADDON_MAIN_LEN || strcmp(name + n - 3, ".be") != 0 ||
        strstr(name, "..") != NULL || name[0] == '.')
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.'))
        {
            return false;
        }
    }

    return true;
}
