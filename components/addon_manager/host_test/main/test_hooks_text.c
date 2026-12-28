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
 * @file test_hooks_text.c
 * @brief The texts of an action's arguments (2026-12-28): up to 255 bytes
 *        each and 512 together in the message's pool, cut at a UTF-8
 *        character boundary, left out when the pool has no room.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_manager_private.h"

static char s_pool[ADDON_ARG_POOL_LEN];

static cJSON *parse(const char *json)
{
    cJSON *w = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(w);
    return w;
}

/* {"t":"<n bytes of c><tail>"} */
static cJSON *one_text(size_t n, char c, const char *tail)
{
    static char json[1024];
    size_t k = (size_t)snprintf(json, sizeof(json), "{\"t\":\"");

    memset(json + k, c, n);
    k += n;
    snprintf(json + k, sizeof(json) - k, "%s\"}", tail);
    return parse(json);
}

static const char *text_of(const addon_arg_t *a)
{
    TEST_ASSERT_EQUAL(ADDON_VAL_STR, a->type);
    return addon_arg_text(a, s_pool);
}

void test_hooks_text_whole_and_cut(void)
{
    addon_arg_t a[ADDON_ARGS_MAX];
    cJSON *w = one_text(200, 'x', "");

    /* a mesh reply of 200 bytes arrives whole */
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(200, strlen(text_of(&a[0])));
    cJSON_Delete(w);

    /* exactly 255 is whole, 300 is cut to 255 */
    w = one_text(255, 'y', "");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(255, strlen(text_of(&a[0])));
    cJSON_Delete(w);
    w = one_text(300, 'z', "");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(255, strlen(text_of(&a[0])));
    TEST_ASSERT_EQUAL('z', text_of(&a[0])[254]);
    cJSON_Delete(w);
}

void test_hooks_text_cut_at_a_character(void)
{
    addon_arg_t a[ADDON_ARGS_MAX];

    /* 254 + a 2-byte character (U+00E9): the cut at 255 would split it */
    cJSON *w = one_text(254, 'a', "\xC3\xA9 more");

    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(254, strlen(text_of(&a[0])));
    cJSON_Delete(w);

    /* 254 + a 3-byte character (U+20AC): stops before it, as 253 + it
       would cut after its first byte, or after its second */
    w = one_text(254, 'a', "\xE2\x82\xAC");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(254, strlen(text_of(&a[0])));
    cJSON_Delete(w);
    w = one_text(253, 'a', "\xE2\x82\xAC");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(253, strlen(text_of(&a[0])));
    cJSON_Delete(w);

    /* a character that ends exactly at 255 stays */
    w = one_text(253, 'a', "\xC3\xA9\xC3\xA9");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(255, strlen(text_of(&a[0])));
    TEST_ASSERT_EQUAL_HEX8(0xA9, (unsigned char)text_of(&a[0])[254]);
    cJSON_Delete(w);
}

void test_hooks_text_pool_limit(void)
{
    addon_arg_t a[ADDON_ARGS_MAX];
    static char json[1024];
    char big[256];
    char mid[201];

    memset(big, 'b', 255);
    big[255] = '\0';
    memset(mid, 'm', 200);
    mid[200] = '\0';

    /* two 255-byte texts take 256 each = the whole pool: the third text
       is left out, the number and the bool after it stay */
    snprintf(json, sizeof(json),
             "{\"a\":\"%s\",\"b\":\"%s\",\"c\":\"third\",\"n\":5,\"f\":true}",
             big, big);

    cJSON *w = parse(json);

    TEST_ASSERT_EQUAL(4, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL_STRING("a", a[0].key);
    TEST_ASSERT_EQUAL(255, strlen(text_of(&a[0])));
    TEST_ASSERT_EQUAL_STRING("b", a[1].key);
    TEST_ASSERT_EQUAL(255, strlen(text_of(&a[1])));
    TEST_ASSERT_EQUAL_STRING("n", a[2].key);
    TEST_ASSERT_EQUAL(ADDON_VAL_INT, a[2].type);
    TEST_ASSERT_EQUAL(5, (int)a[2].v.i);
    TEST_ASSERT_EQUAL_STRING("f", a[3].key);
    TEST_ASSERT_EQUAL(ADDON_VAL_BOOL, a[3].type);
    TEST_ASSERT_TRUE(a[3].v.b);
    cJSON_Delete(w);

    /* 255 + 200 leave 512 - 256 - 201 = 55 bytes: the third text is cut
       to 54 and a fourth is left out */
    snprintf(json, sizeof(json),
             "{\"a\":\"%s\",\"b\":\"%s\",\"c\":\"%s\",\"d\":\"x\",\"n\":1}",
             big, mid, big);
    w = parse(json);
    TEST_ASSERT_EQUAL(4, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL(200, strlen(text_of(&a[1])));
    TEST_ASSERT_EQUAL(54, strlen(text_of(&a[2])));
    TEST_ASSERT_EQUAL_STRING("n", a[3].key);            /* d: no room */
    cJSON_Delete(w);
}

void test_hooks_text_pool_edges(void)
{
    addon_arg_t a[ADDON_ARGS_MAX];
    static char json[1024];
    char big[256];
    char b254[255];

    memset(big, 'b', 255);
    big[255] = '\0';
    memset(b254, 'c', 254);
    b254[254] = '\0';

    /* 256 + 255 = 511 used: one byte left, room for an empty text only */
    snprintf(json, sizeof(json),
             "{\"a\":\"%s\",\"b\":\"%s\",\"c\":\"xyz\",\"d\":\"w\"}", big, b254);

    cJSON *w = parse(json);

    TEST_ASSERT_EQUAL(3, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool,
                                              sizeof(s_pool)));
    TEST_ASSERT_EQUAL_STRING("c", a[2].key);
    TEST_ASSERT_EQUAL_STRING("", text_of(&a[2]));       /* cut to nothing */
    cJSON_Delete(w);

    /* a pool of no bytes: no text at all; numbers still pass */
    w = parse("{\"a\":\"hi\",\"n\":2}");
    TEST_ASSERT_EQUAL(1, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool, 0));
    TEST_ASSERT_EQUAL_STRING("n", a[0].key);
    TEST_ASSERT_EQUAL(ADDON_VAL_INT, a[0].type);

    /* an empty text takes its NUL: "" and "" fit a pool of 2 bytes only */
    cJSON_Delete(w);
    w = parse("{\"a\":\"\",\"b\":\"\",\"c\":\"\"}");
    TEST_ASSERT_EQUAL(2, addon_args_from_json(w, a, ADDON_ARGS_MAX, s_pool, 2));
    TEST_ASSERT_EQUAL_STRING("", addon_arg_text(&a[1], s_pool));
    cJSON_Delete(w);
}
