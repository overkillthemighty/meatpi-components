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
 * @file test_store.c
 * @brief The permissioned helpers' pure parts: a value's text as value()
 *        hands it over, an add-on's own value space, and the store (each
 *        kind of value written and read back, keys, removal, the 4 KB and
 *        64-key limits, a kv.json made canonical, malformed files refused).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_lib.h"

static char st[ADDON_STORE_MAX];
static char nx[ADDON_STORE_MAX];
static size_t st_len;

static esp_err_t set(const char *key, const addon_sval_t *v)
{
    size_t n = 0;
    esp_err_t e = addon_store_set(st, st_len, key, v, nx, sizeof(nx), &n);

    if (e == ESP_OK)
    {
        memcpy(st, nx, n);
        st_len = n;
    }

    return e;
}

static addon_sval_t sv_int(int64_t i)
{
    addon_sval_t v;

    memset(&v, 0, sizeof(v));
    v.type = ADDON_SV_INT;
    v.i = i;
    return v;
}

static addon_sval_t sv_str(const char *s)
{
    addon_sval_t v;

    memset(&v, 0, sizeof(v));
    v.type = ADDON_SV_STR;
    snprintf(v.s, sizeof(v.s), "%s", s);
    return v;
}

void test_value_text_and_space(void)
{
    int64_t i = 0;
    double f = 0;

    TEST_ASSERT_EQUAL(ADDON_TEXT_INT, addon_text_number("42", &i, &f));
    TEST_ASSERT_EQUAL_INT64(42, i);
    TEST_ASSERT_EQUAL(ADDON_TEXT_INT, addon_text_number("-9223372036854775808", &i, &f));
    TEST_ASSERT_TRUE(i < 0);
    TEST_ASSERT_EQUAL(ADDON_TEXT_REAL, addon_text_number("9223372036854775808", &i, &f));
    TEST_ASSERT_EQUAL(ADDON_TEXT_REAL, addon_text_number("-3.25", &i, &f));
    TEST_ASSERT_EQUAL_DOUBLE(-3.25, f);
    TEST_ASSERT_EQUAL(ADDON_TEXT_REAL, addon_text_number("1e3", &i, &f));
    TEST_ASSERT_EQUAL_DOUBLE(1000.0, f);

    static const char *const TEXTS[] =
    {
        "", "+1", " 1", "1 ", "0x10", "nan", "inf", "-", "1.", ".5", "1e", "01",
        "true", "12a", "1e999", "--1",
    };

    for (size_t k = 0; k < sizeof(TEXTS) / sizeof(TEXTS[0]); k++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ADDON_TEXT_STRING, addon_text_number(TEXTS[k], &i, &f),
                                  TEXTS[k]);
    }

    TEST_ASSERT_EQUAL(ADDON_TEXT_STRING, addon_text_number(NULL, &i, &f));

    /* an add-on's own space: "<id>." and more */
    TEST_ASSERT_TRUE(addon_name_in_space("demo.count", "demo"));
    TEST_ASSERT_FALSE(addon_name_in_space("demo", "demo"));
    TEST_ASSERT_FALSE(addon_name_in_space("demox.count", "demo"));
    TEST_ASSERT_FALSE(addon_name_in_space("autopid.rpm", "demo"));
    TEST_ASSERT_FALSE(addon_name_in_space("demo.count", ""));
}

void test_store_values(void)
{
    addon_sval_t v;

    memcpy(st, "{}", 2);
    st_len = 2;

    /* each kind, written and read back */
    TEST_ASSERT_EQUAL(ESP_OK, set("count", &(addon_sval_t){ .type = ADDON_SV_INT,
                                                           .i = -9007199254740993LL }));
    TEST_ASSERT_EQUAL(ESP_OK, set("ratio", &(addon_sval_t){ .type = ADDON_SV_REAL,
                                                           .f = 2.0 }));
    TEST_ASSERT_EQUAL(ESP_OK, set("on", &(addon_sval_t){ .type = ADDON_SV_BOOL,
                                                        .b = true }));
    v = sv_str("say \"hi\"\\\ttab\nnl caf\xC3\xA9");
    TEST_ASSERT_EQUAL(ESP_OK, set("note", &v));

    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "count", &v));
    TEST_ASSERT_EQUAL(ADDON_SV_INT, v.type);
    TEST_ASSERT_EQUAL_INT64(-9007199254740993LL, v.i);
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "ratio", &v));
    TEST_ASSERT_EQUAL(ADDON_SV_REAL, v.type);           /* 2.0 stays a real */
    TEST_ASSERT_EQUAL_DOUBLE(2.0, v.f);
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "on", &v));
    TEST_ASSERT_EQUAL(ADDON_SV_BOOL, v.type);
    TEST_ASSERT_TRUE(v.b);
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "note", &v));
    TEST_ASSERT_EQUAL_STRING("say \"hi\"\\\ttab\nnl caf\xC3\xA9", v.s);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_store_get(st, st_len, "gone", &v));

    /* replaced in place of its old value: one of each key, set last */
    v = sv_int(7);
    TEST_ASSERT_EQUAL(ESP_OK, set("count", &v));
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "count", &v));
    TEST_ASSERT_EQUAL_INT64(7, v.i);

    char key[ADDON_STORE_KEY_LEN];
    static const char *const ORDER[] = { "ratio", "on", "note", "count" };

    for (size_t k = 0; k < 4; k++)
    {
        TEST_ASSERT_TRUE(addon_store_key_at(st, st_len, k, key));
        TEST_ASSERT_EQUAL_STRING(ORDER[k], key);
    }

    TEST_ASSERT_FALSE(addon_store_key_at(st, st_len, 4, key));

    /* removed; removing what is not there is no error */
    size_t n = 0;

    TEST_ASSERT_EQUAL(ESP_OK, addon_store_remove(st, st_len, "on", nx, sizeof(nx), &n));
    memcpy(st, nx, n);
    st_len = n;
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_store_get(st, st_len, "on", &v));
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_remove(st, st_len, "on", nx, sizeof(nx), &n));
    TEST_ASSERT_EQUAL(st_len, n);

    /* refused: bad keys, a text too long or with a control character, a
       real that is not finite; the store is untouched */
    size_t before = st_len;

    v = sv_int(1);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("", &v));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("a b", &v));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("a\"b", &v));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("k_longer_than_thirty_one_chars_x", &v));
    v = sv_str("bell\x07");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("k", &v));
    v.type = ADDON_SV_REAL;
    v.f = 1.0 / 0.0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("k", &v));
    v.type = 0;
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, set("k", &v));
    TEST_ASSERT_EQUAL(before, st_len);

    char t256[ADDON_STORE_STR_MAX + 2];

    memset(t256, 'a', sizeof(t256));
    t256[ADDON_STORE_STR_MAX] = '\0';
    TEST_ASSERT_TRUE(addon_store_text_ok(t256, ADDON_STORE_STR_MAX));
    TEST_ASSERT_FALSE(addon_store_text_ok(t256, ADDON_STORE_STR_MAX + 1));
    TEST_ASSERT_FALSE(addon_store_text_ok("a\0b", 3));
}

void test_store_limits_and_load(void)
{
    addon_sval_t v;
    char key[16];
    size_t n = 0;

    /* 4 KB: texts of 255 until the next one does not fit; the store keeps
       what it had */
    memcpy(st, "{}", 2);
    st_len = 2;
    memset(&v, 'x', sizeof(v.s));
    v.type = ADDON_SV_STR;
    v.s[ADDON_STORE_STR_MAX] = '\0';

    int k = 0;
    esp_err_t e;

    do
    {
        snprintf(key, sizeof(key), "k%d", k++);
        e = set(key, &v);
    } while (e == ESP_OK);

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, e);
    TEST_ASSERT_TRUE(st_len <= ADDON_STORE_MAX);
    TEST_ASSERT_TRUE(st_len > ADDON_STORE_MAX - 300);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_store_get(st, st_len, key, &v));

    /* 64 keys: the 65th refused */
    memcpy(st, "{}", 2);
    st_len = 2;
    v = sv_int(1);

    for (k = 0; k < ADDON_STORE_KEYS_MAX; k++)
    {
        snprintf(key, sizeof(key), "k%d", k);
        TEST_ASSERT_EQUAL(ESP_OK, set(key, &v));
    }

    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, set("one_more", &v));
    TEST_ASSERT_EQUAL(ESP_OK, set("k3", &v));           /* a key it has: fine */

    /* a kv.json as a person might write it: spaces, a key twice (the
       last stays), every kind */
    static const char FILE1[] =
        "{ \"a\" : 1, \"b\": \"x\\u0041\\/\", \"c\": false,\n \"a\": 2.5e1, \"d\": -0 }";

    TEST_ASSERT_EQUAL(ESP_OK, addon_store_load(FILE1, strlen(FILE1), st, sizeof(st),
                                               &st_len));
    TEST_ASSERT_EQUAL_STRING_LEN("{\"b\":\"xA/\",\"c\":false,\"a\":25.0,\"d\":0}", st,
                                 st_len);
    TEST_ASSERT_EQUAL(ESP_OK, addon_store_get(st, st_len, "a", &v));
    TEST_ASSERT_EQUAL(ADDON_SV_REAL, v.type);
    TEST_ASSERT_EQUAL_DOUBLE(25.0, v.f);

    /* refused files: not an object, nulls, nested values, bad keys, text
       after the object, cut short, a 65th key */
    static const char *const BAD[] =
    {
        "", "[]", "{", "{\"a\":null}", "{\"a\":[1]}", "{\"a\":{}}", "{\"a b\":1}",
        "{\"a\":1}x", "{\"a\":1,}", "{\"a\" 1}", "{\"a\":\"\x07\"}", "{\"a\":nan}",
        "{\"a\":01}", "{\"a\":\"unterminated}", "{,}", "{\"a\":1 \"b\":2}",
    };

    for (size_t b = 0; b < sizeof(BAD) / sizeof(BAD[0]); b++)
    {
        TEST_ASSERT_NOT_EQUAL_MESSAGE(ESP_OK, addon_store_load(BAD[b], strlen(BAD[b]), st,
                                                               sizeof(st), &n), BAD[b]);
    }

    static char many[ADDON_STORE_MAX];
    size_t at = (size_t)snprintf(many, sizeof(many), "{");

    for (k = 0; k <= ADDON_STORE_KEYS_MAX; k++)
    {
        at += (size_t)snprintf(many + at, sizeof(many) - at, "%s\"k%d\":1", k ? "," : "", k);
    }

    at += (size_t)snprintf(many + at, sizeof(many) - at, "}");
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, addon_store_load(many, at, st, sizeof(st), &n));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, addon_store_load(many, ADDON_STORE_MAX + 1, st,
                                                             sizeof(st), &n));
}
