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
 * @file addon_store.c
 * @brief PURE: an add-on's key/value store (the `store` binding) as its
 *        own JSON text: {"key":value,...}, canonical, 4 KB and 64 keys at
 *        most. Each change writes a new text into a buffer of the
 *        caller's, so a change that does not fit leaves the old one
 *        whole. Read with the manifest's scanner (addon_json.c), which
 *        allocates nothing. Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_lib.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

/* one member: its key and its value */
typedef struct
{
    char         key[ADDON_STORE_KEY_LEN];
    addon_sval_t v;
} member_t;

bool addon_store_key_ok(const char *key)
{
    size_t n = 0;

    for (; key != NULL && key[n] != '\0'; n++)
    {
        char c = key[n];

        if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '_' || c == '-' || c == '.' ||
              c == ':'))
        {
            return false;
        }
    }

    return n >= 1 && n < ADDON_STORE_KEY_LEN;
}

bool addon_store_text_ok(const char *s, size_t len)
{
    if (s == NULL || len > ADDON_STORE_STR_MAX)
    {
        return false;
    }

    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char)s[i];

        if (c < 0x20 && c != '\t' && c != '\n' && c != '\r')
        {
            return false;               /* NUL among them */
        }
    }

    return true;
}

static bool read_value(addon_js_t *j, addon_sval_t *v)
{
    char tok[32];
    size_t n = 0;
    bool fit;

    memset(v, 0, sizeof(*v));
    addon_js_ws(j);

    if (j->p < j->end && *j->p == '"')
    {
        v->type = ADDON_SV_STR;
        return addon_js_string(j, v->s, sizeof(v->s), &fit) && fit &&
               addon_store_text_ok(v->s, strlen(v->s));
    }

    if (addon_js_literal(j, "true"))
    {
        v->type = ADDON_SV_BOOL;
        v->b = true;
        return true;
    }

    if (addon_js_literal(j, "false"))
    {
        v->type = ADDON_SV_BOOL;
        return true;
    }

    while (j->p < j->end && n + 1 < sizeof(tok) &&
           (strchr("+-.eE", *j->p) != NULL || (*j->p >= '0' && *j->p <= '9')))
    {
        tok[n++] = *j->p++;
    }

    tok[n] = '\0';

    switch (addon_text_number(tok, &v->i, &v->f))
    {
        case ADDON_TEXT_INT:  v->type = ADDON_SV_INT; return true;
        case ADDON_TEXT_REAL: v->type = ADDON_SV_REAL; return true;
        default:              return false;
    }
}

/* the next member of the object (after its '{' or a ','); 0: the object
   ended, 1: a member, -1: malformed */
static int next_member(addon_js_t *j, bool *first, member_t *m)
{
    bool fit;

    if (addon_js_eat(j, '}'))
    {
        return 0;
    }

    if (!*first && !addon_js_eat(j, ','))
    {
        return -1;
    }

    *first = false;

    if (!addon_js_string(j, m->key, sizeof(m->key), &fit) || !fit ||
        !addon_store_key_ok(m->key) || !addon_js_eat(j, ':') ||
        !read_value(j, &m->v))
    {
        return -1;
    }

    return 1;
}

static bool open_object(addon_js_t *j, const char *st, size_t len, char *err,
                        size_t err_len)
{
    j->p = st;
    j->end = st + len;
    j->err = err;
    j->err_len = err_len;
    j->too_deep = false;
    return st != NULL && addon_js_eat(j, '{');
}

/* ---- writing ------------------------------------------------------------ */

typedef struct
{
    char  *buf;
    size_t cap;
    size_t len;
    bool   over;
} wr_t;

static void put(wr_t *w, const char *s, size_t n)
{
    if (w->over || n > w->cap - w->len)
    {
        w->over = true;
        return;
    }

    memcpy(w->buf + w->len, s, n);
    w->len += n;
}

static void put_text(wr_t *w, const char *s)
{
    put(w, "\"", 1);

    for (; *s != '\0'; s++)
    {
        switch (*s)
        {
            case '"':  put(w, "\\\"", 2); break;
            case '\\': put(w, "\\\\", 2); break;
            case '\t': put(w, "\\t", 2); break;
            case '\n': put(w, "\\n", 2); break;
            case '\r': put(w, "\\r", 2); break;
            default:   put(w, s, 1); break;
        }
    }

    put(w, "\"", 1);
}

static void put_member(wr_t *w, bool first, const char *key,
                       const addon_sval_t *v)
{
    char num[40];
    int n = 0;

    if (!first)
    {
        put(w, ",", 1);
    }

    put_text(w, key);
    put(w, ":", 1);

    switch (v->type)
    {
        case ADDON_SV_INT:
            n = snprintf(num, sizeof(num), "%" PRId64, v->i);
            put(w, num, (size_t)n);
            break;

        case ADDON_SV_REAL:
            n = snprintf(num, sizeof(num), "%.17g", v->f);
            put(w, num, (size_t)n);

            /* a whole real stays a real when read back */
            if (strpbrk(num, ".eE") == NULL)
            {
                put(w, ".0", 2);
            }

            break;

        case ADDON_SV_BOOL:
            put(w, v->b ? "true" : "false", v->b ? 4 : 5);
            break;

        default:
            put_text(w, v->s);
            break;
    }
}

static bool value_ok(const addon_sval_t *v)
{
    switch (v->type)
    {
        case ADDON_SV_INT:
        case ADDON_SV_BOOL:
            return true;

        case ADDON_SV_REAL:
            return v->f == v->f && v->f - v->f == 0.0;  /* finite */

        case ADDON_SV_STR:
            return addon_store_text_ok(v->s, strnlen(v->s, sizeof(v->s)));

        default:
            return false;
    }
}

/* every member of @p st but @p skip copied to @p w, then @p key: @p v
   when @p v is given. *n: the members written */
static esp_err_t rewrite(const char *st, size_t len, const char *skip,
                         const char *key, const addon_sval_t *v, wr_t *w,
                         size_t *n)
{
    addon_js_t j;
    char err[8];
    member_t m;
    bool first = true;
    int r;

    *n = 0;

    if (!open_object(&j, st, len, err, sizeof(err)))
    {
        return ESP_ERR_INVALID_ARG;
    }

    put(w, "{", 1);

    while ((r = next_member(&j, &first, &m)) == 1)
    {
        if (skip != NULL && strcmp(m.key, skip) == 0)
        {
            continue;
        }

        put_member(w, *n == 0, m.key, &m.v);
        (*n)++;
    }

    if (r < 0)
    {
        return ESP_ERR_INVALID_ARG;
    }

    addon_js_ws(&j);

    if (j.p != j.end)
    {
        return ESP_ERR_INVALID_ARG;     /* text after the object */
    }

    if (v != NULL)
    {
        put_member(w, *n == 0, key, v);
        (*n)++;
    }

    put(w, "}", 1);
    return w->over ? ESP_ERR_INVALID_SIZE
         : (*n > ADDON_STORE_KEYS_MAX) ? ESP_ERR_NO_MEM : ESP_OK;
}

esp_err_t addon_store_set(const char *st, size_t len, const char *key,
                          const addon_sval_t *v, char *out, size_t cap,
                          size_t *olen)
{
    if (!addon_store_key_ok(key) || v == NULL || !value_ok(v) || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    wr_t w = { out, (cap < ADDON_STORE_MAX) ? cap : ADDON_STORE_MAX, 0, false };
    size_t n;
    esp_err_t e = rewrite(st, len, key, key, v, &w, &n);

    if (e == ESP_OK)
    {
        *olen = w.len;
    }

    return e;
}

esp_err_t addon_store_remove(const char *st, size_t len, const char *key,
                             char *out, size_t cap, size_t *olen)
{
    if (key == NULL || out == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    wr_t w = { out, (cap < ADDON_STORE_MAX) ? cap : ADDON_STORE_MAX, 0, false };
    size_t n;
    esp_err_t e = rewrite(st, len, key, NULL, NULL, &w, &n);

    if (e == ESP_OK)
    {
        *olen = w.len;
    }

    return e;
}

esp_err_t addon_store_get(const char *st, size_t len, const char *key,
                          addon_sval_t *v)
{
    addon_js_t j;
    char err[8];
    member_t m;
    bool first = true;
    bool found = false;
    int r;

    if (key == NULL || v == NULL || !open_object(&j, st, len, err, sizeof(err)))
    {
        return ESP_ERR_INVALID_ARG;
    }

    while ((r = next_member(&j, &first, &m)) == 1)
    {
        if (strcmp(m.key, key) == 0)
        {
            *v = m.v;                   /* canonical: one of each key */
            found = true;
        }
    }

    return (r < 0) ? ESP_ERR_INVALID_ARG : found ? ESP_OK : ESP_ERR_NOT_FOUND;
}

bool addon_store_key_at(const char *st, size_t len, size_t i,
                        char key[ADDON_STORE_KEY_LEN])
{
    addon_js_t j;
    char err[8];
    member_t m;
    bool first = true;

    if (!open_object(&j, st, len, err, sizeof(err)))
    {
        return false;
    }

    for (size_t k = 0; next_member(&j, &first, &m) == 1; k++)
    {
        if (k == i)
        {
            memcpy(key, m.key, ADDON_STORE_KEY_LEN);
            return true;
        }
    }

    return false;
}

esp_err_t addon_store_load(const char *in, size_t len, char *out, size_t cap,
                           size_t *olen)
{
    addon_js_t j;
    char err[8];
    member_t m;
    bool first = true;
    int r;
    size_t keys = 0;

    if (in == NULL || out == NULL || cap < 2)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (len > ADDON_STORE_MAX)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    /* checked whole first: a file that is not a store is not half taken */
    if (!open_object(&j, in, len, err, sizeof(err)))
    {
        return ESP_ERR_INVALID_ARG;
    }

    while ((r = next_member(&j, &first, &m)) == 1)
    {
        keys++;
    }

    addon_js_ws(&j);

    if (r < 0 || j.p != j.end)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (keys > ADDON_STORE_KEYS_MAX)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    /* then written canonical: a member is left out when the same key
       comes again later (the last one stays) */
    wr_t w = { out, (cap < ADDON_STORE_MAX) ? cap : ADDON_STORE_MAX, 0, false };
    size_t n = 0;

    (void)open_object(&j, in, len, err, sizeof(err));
    first = true;
    put(&w, "{", 1);

    while (next_member(&j, &first, &m) == 1)
    {
        addon_js_t later = j;
        bool later_first = false;
        member_t m2;
        bool again = false;

        while (!again && next_member(&later, &later_first, &m2) == 1)
        {
            again = strcmp(m2.key, m.key) == 0;
        }

        if (!again)
        {
            put_member(&w, n == 0, m.key, &m.v);
            n++;
        }
    }

    put(&w, "}", 1);

    if (w.over)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    size_t have = w.len;

    *olen = have;
    return ESP_OK;
}
