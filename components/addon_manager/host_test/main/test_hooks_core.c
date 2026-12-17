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
 * @file test_hooks_core.c
 * @brief The hooks' pure core: fits or fails as a whole, the names, the
 *        value cache as readers see it, a rule's `with` as the handler's
 *        arguments and the action queue (full: dropped).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_manager_private.h"

static addon_hooks_t h;

static void hooks(uint8_t st, uint8_t ev, uint8_t act, uint8_t val,
                  uint8_t set)
{
    memset(&h, 0, sizeof(h));
    h.n_status = st;
    h.n_events = ev;
    h.n_actions = act;
    h.n_values = val;
    h.n_settings = set;
}

void test_hooks_fit_as_a_whole(void)
{
    addon_room_t room = { .sources = 8, .actions = 8, .values = 8,
                          .statuses = 3, .settings = 64 };
    addon_room_t need;
    char err[ADDON_DETAIL_LEN];

    hooks(3, 8, 4, 16, 12);
    addon_hooks_need(&h, &need);
    TEST_ASSERT_EQUAL(8, need.sources);
    TEST_ASSERT_EQUAL(1, need.values);      /* one reader, all its values */
    TEST_ASSERT_EQUAL(1, need.settings);    /* one descriptor             */
    TEST_ASSERT_TRUE(addon_hooks_fit(&h, &room, err, sizeof(err)));

    hooks(4, 0, 0, 0, 0);
    TEST_ASSERT_FALSE(addon_hooks_fit(&h, &room, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("statuses: the firmware has room for 3 more, "
                             "this asks for 4", err);

    hooks(0, 9, 0, 0, 0);
    TEST_ASSERT_FALSE(addon_hooks_fit(&h, &room, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("events: the firmware has room for 8 more, "
                             "this asks for 9", err);

    room.actions = 0;
    hooks(0, 0, 1, 0, 0);
    TEST_ASSERT_FALSE(addon_hooks_fit(&h, &room, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("actions: the firmware has room for 0 more, "
                             "this asks for 1", err);

    room.values = 0;
    hooks(0, 0, 0, 1, 0);
    TEST_ASSERT_FALSE(addon_hooks_fit(&h, &room, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("values: the firmware has room for 0 more, "
                             "this asks for 1", err);

    room.settings = 0;
    hooks(0, 0, 0, 0, 1);
    TEST_ASSERT_FALSE(addon_hooks_fit(&h, &room, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("settings: the firmware has room for 0 more, "
                             "this asks for 1", err);

    /* nothing asked fits in nothing */
    hooks(0, 0, 0, 0, 0);
    memset(&room, 0, sizeof(room));
    TEST_ASSERT_TRUE(addon_hooks_fit(&h, &room, err, sizeof(err)));

    /* the room is the smaller of the registry's and the engine's */
    addon_room_t a = { 10, 9, 15, 8, 40 };
    addon_room_t b = { 8, 8, 8, 2, 64 };

    addon_room_min(&a, &b);
    TEST_ASSERT_EQUAL(8, a.sources);
    TEST_ASSERT_EQUAL(8, a.actions);
    TEST_ASSERT_EQUAL(8, a.values);
    TEST_ASSERT_EQUAL(2, a.statuses);
    TEST_ASSERT_EQUAL(40, a.settings);
}

void test_hooks_names(void)
{
    char name[ADDON_HOOK_NAME_LEN];

    TEST_ASSERT_TRUE(addon_hook_name(name, sizeof(name), "roundtrip", "ping"));
    TEST_ASSERT_EQUAL_STRING("roundtrip.ping", name);
    /* the longest: 15 + '.' + 15 */
    TEST_ASSERT_TRUE(addon_hook_name(name, sizeof(name), "abcdefghijklmno",
                                     "pqrstuvwxyz_012"));
    TEST_ASSERT_EQUAL(31, strlen(name));
    TEST_ASSERT_FALSE(addon_hook_name(name, 8, "roundtrip", "ping"));

    TEST_ASSERT_TRUE(addon_status_id_ok("demo", "demo"));
    TEST_ASSERT_TRUE(addon_status_id_ok("demo", "demo_ready"));
    TEST_ASSERT_FALSE(addon_status_id_ok("demo", "demox"));
    TEST_ASSERT_FALSE(addon_status_id_ok("demo", "demo_"));
    TEST_ASSERT_FALSE(addon_status_id_ok("demo", "dem"));
    TEST_ASSERT_FALSE(addon_status_id_ok("demo", "wifi"));
    TEST_ASSERT_FALSE(addon_status_id_ok("demo", "demo_0123456789a"));
    TEST_ASSERT_TRUE(addon_hook_name_ok("count_2"));
    TEST_ASSERT_FALSE(addon_hook_name_ok("a.b"));

    hooks(0, 0, 0, 2, 0);
    snprintf(h.value[0].name, sizeof(h.value[0].name), "count");
    snprintf(h.value[1].name, sizeof(h.value[1].name), "temp");
    TEST_ASSERT_EQUAL(1, addon_value_index(&h, "demo", "demo.temp"));
    TEST_ASSERT_EQUAL(0, addon_value_index(&h, "demo", "demo.count"));
    TEST_ASSERT_EQUAL(-1, addon_value_index(&h, "demo", "demo.counts"));
    TEST_ASSERT_EQUAL(-1, addon_value_index(&h, "demo", "demox.count"));
    TEST_ASSERT_EQUAL(-1, addon_value_index(&h, "demo", "demo"));
    TEST_ASSERT_EQUAL(-1, addon_value_index(&h, "demo", NULL));
}

void test_hooks_value_cache(void)
{
    addon_val_t v;
    char out[64];

    memset(&v, 0, sizeof(v));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_val_render(&v, out, sizeof(out)));

    v.type = ADDON_VAL_INT;
    v.v.i = -42;
    TEST_ASSERT_EQUAL(ESP_OK, addon_val_render(&v, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("-42", out);

    v.type = ADDON_VAL_REAL;
    v.v.f = 12.5;
    TEST_ASSERT_EQUAL(ESP_OK, addon_val_render(&v, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("12.5", out);

    v.type = ADDON_VAL_BOOL;
    v.v.b = true;
    TEST_ASSERT_EQUAL(ESP_OK, addon_val_render(&v, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("true", out);

    v.type = ADDON_VAL_STR;
    snprintf(v.v.s, sizeof(v.v.s), "open");
    TEST_ASSERT_EQUAL(ESP_OK, addon_val_render(&v, out, 3));
    TEST_ASSERT_EQUAL_STRING("op", out);    /* cut to the reader's room */

    /* cleared: missing again (what a stop does to every value) */
    memset(&v, 0, sizeof(v));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_val_render(&v, out, sizeof(out)));
}

void test_hooks_args_from_with(void)
{
    cJSON *w = cJSON_Parse("{\"n\":\"7\",\"k\":3,\"x\":2.5,\"on\":true,"
                           "\"undo\":false,\"o\":{\"a\":1},\"l\":[1],"
                           "\"z\":null,\"a_key_much_too_long\":1,"
                           "\"big\":1e300,\"neg\":-9007199254740992,"
                           "\"t\":\"0123456789012345678901234567890123456789"
                           "0123456789\"}");
    addon_arg_t a[ADDON_ARGS_MAX];

    TEST_ASSERT_NOT_NULL(w);

    size_t n = addon_args_from_json(w, a, ADDON_ARGS_MAX);

    TEST_ASSERT_EQUAL(8, n);
    TEST_ASSERT_EQUAL_STRING("n", a[0].key);
    TEST_ASSERT_EQUAL(ADDON_VAL_STR, a[0].val.type);  /* a template: text */
    TEST_ASSERT_EQUAL_STRING("7", a[0].val.v.s);
    TEST_ASSERT_EQUAL(ADDON_VAL_INT, a[1].val.type);
    TEST_ASSERT_EQUAL(3, (int)a[1].val.v.i);
    TEST_ASSERT_EQUAL(ADDON_VAL_REAL, a[2].val.type);
    TEST_ASSERT_EQUAL(ADDON_VAL_BOOL, a[3].val.type);
    TEST_ASSERT_TRUE(a[3].val.v.b);
    TEST_ASSERT_EQUAL_STRING("undo", a[4].key);
    TEST_ASSERT_FALSE(a[4].val.v.b);
    TEST_ASSERT_EQUAL_STRING("big", a[5].key);        /* o, l, z skipped */
    TEST_ASSERT_EQUAL(ADDON_VAL_REAL, a[5].val.type);
    TEST_ASSERT_EQUAL(ADDON_VAL_INT, a[6].val.type);
    TEST_ASSERT_TRUE(a[6].val.v.i == -9007199254740992LL);
    TEST_ASSERT_EQUAL(47, strlen(a[7].val.v.s));      /* cut at 47 */

    /* at most max; not an object: none */
    TEST_ASSERT_EQUAL(2, addon_args_from_json(w, a, 2));
    TEST_ASSERT_EQUAL(0, addon_args_from_json(NULL, a, ADDON_ARGS_MAX));
    cJSON_Delete(w);
    w = cJSON_Parse("[1,2]");
    TEST_ASSERT_EQUAL(0, addon_args_from_json(w, a, ADDON_ARGS_MAX));
    cJSON_Delete(w);
}

void test_hooks_action_queue(void)
{
    static addon_actq_t q;
    addon_act_msg_t m;
    addon_act_msg_t out;

    memset(&q, 0, sizeof(q));
    memset(&m, 0, sizeof(m));
    TEST_ASSERT_FALSE(addon_actq_pop(&q, &out));

    for (int i = 0; i < ADDON_ACTQ_LEN; i++)
    {
        m.slot = (uint8_t)(i % 2);
        m.gen = (uint32_t)i;
        TEST_ASSERT_TRUE(addon_actq_push(&q, &m));
    }

    /* full: the next is refused (the caller drops and counts it) */
    TEST_ASSERT_FALSE(addon_actq_push(&q, &m));
    TEST_ASSERT_TRUE(addon_actq_pop(&q, &out));
    TEST_ASSERT_EQUAL(0, out.gen);                     /* oldest first */
    m.gen = 100;
    TEST_ASSERT_TRUE(addon_actq_push(&q, &m));         /* wraps        */

    /* the rest in order, the wrapped one last */
    uint32_t last = 0;
    int n = 0;

    for (; addon_actq_pop(&q, &out); n++)
    {
        TEST_ASSERT_TRUE(n == 0 || out.gen > last);
        last = out.gen;
    }

    TEST_ASSERT_EQUAL(ADDON_ACTQ_LEN, n);
    TEST_ASSERT_EQUAL(100, last);
    TEST_ASSERT_EQUAL(0, q.n);
}

void test_hooks_setting_defaults(void)
{
    static addon_manifest_t m;
    static const char doc[] =
        "{\"id\":\"a\",\"version\":\"1\",\"settings\":["
        "{\"key\":\"n\",\"type\":\"int\",\"default\":7},"
        "{\"key\":\"s\",\"type\":\"string\",\"default\":\"hello\"},"
        "{\"key\":\"e\",\"type\":\"string\"},"
        "{\"key\":\"l\",\"type\":\"string\",\"max_len\":600,\"default\":\"x\"}]}";
    char err[ADDON_DETAIL_LEN];
    char text[ADDON_SET_STR_DEFAULT + 1];
    addon_setval_t v;

    TEST_ASSERT_EQUAL(ESP_OK, addon_manifest_parse(doc, strlen(doc), &m, err,
                                                   sizeof(err)));

    const addon_hooks_t *h = &m.hooks;

    /* the text block: max_len + 1 for each string, nothing for the int */
    TEST_ASSERT_EQUAL(64 + 64 + 601, addon_settings_text_size(h));
    TEST_ASSERT_EQUAL_STRING("", addon_setting_default_str(h, &h->setting[0]));
    TEST_ASSERT_EQUAL_STRING("", addon_setting_default_str(h, &h->setting[2]));

    memset(&v, 0, sizeof(v));
    addon_setval_default(h, &h->setting[0], &v);    /* no text: s stays NULL */
    TEST_ASSERT_EQUAL(7, v.i);
    TEST_ASSERT_NULL(v.s);

    v.s = text;
    addon_setval_default(h, &h->setting[1], &v);
    TEST_ASSERT_EQUAL_STRING("hello", v.s);
    addon_setval_default(h, &h->setting[2], &v);
    TEST_ASSERT_EQUAL_STRING("", v.s);
}
