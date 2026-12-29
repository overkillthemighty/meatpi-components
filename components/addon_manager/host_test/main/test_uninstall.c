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
 * @file test_uninstall.c
 * @brief Settings on install and uninstall (2026-12-18), the pure parts:
 *        the route and the `settings=` query of DELETE /api/addons/<id>,
 *        the leftover saved settings, and the check of a stored section
 *        against the manifest at load.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_manager_private.h"
#include "addon_uninstall.h"

static void route_is(const char *uri, addon_route_t want, const char *id,
                     const char *query)
{
    char got[32];
    const char *q = NULL;

    TEST_ASSERT_EQUAL_MESSAGE(want, addon_route_parse(uri, got, sizeof(got), &q),
                              uri);

    if (want != ADDON_ROUTE_BAD)
    {
        TEST_ASSERT_EQUAL_STRING_MESSAGE(id, got, uri);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(query, q, uri);
    }
}

void test_uninstall_route(void)
{
    route_is("/api/addons/hello", ADDON_ROUTE_UNINSTALL, "hello", "");
    route_is("/api/addons/hello?settings=keep", ADDON_ROUTE_UNINSTALL, "hello",
             "settings=keep");
    route_is("/api/addons/hello/settings", ADDON_ROUTE_SETTINGS, "hello", "");
    route_is("/api/addons/hello/settings?x=1", ADDON_ROUTE_SETTINGS, "hello",
             "x=1");
    /* an id past the add-on's 15 characters still parses: addon_id_ok()
       refuses it with its own sentence */
    route_is("/api/addons/abcdefghijklmnopqrst", ADDON_ROUTE_UNINSTALL,
             "abcdefghijklmnopqrst", "");

    route_is("/api/addons", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/?settings=keep", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/hello/", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/hello/settingsx", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/hello/other", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/hello/settings/x", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addon/hello", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/0123456789012345678901234567890123", ADDON_ROUTE_BAD,
             "", "");                   /* longer than the id buffer */
}

static void query_is(const char *q, addon_settings_mode_t want)
{
    addon_settings_mode_t m = ADDON_SETTINGS_DELETE;
    const char *r = addon_uninstall_query(q, &m);

    TEST_ASSERT_EQUAL_MESSAGE(want, m, q);

    if (want == ADDON_SETTINGS_NONE)
    {
        TEST_ASSERT_EQUAL_STRING_MESSAGE(
            "settings must be keep or delete (keep saves the add-on's settings "
            "for a later install, delete removes them)", r, q);
    }
    else
    {
        TEST_ASSERT_NULL_MESSAGE(r, q);
    }
}

void test_uninstall_query(void)
{
    query_is("settings=keep", ADDON_SETTINGS_KEEP);
    query_is("settings=delete", ADDON_SETTINGS_DELETE);
    query_is("a=1&settings=delete", ADDON_SETTINGS_DELETE);
    query_is("settings=keep&b=2", ADDON_SETTINGS_KEEP);
    query_is("settings=keep&settings=delete", ADDON_SETTINGS_KEEP);
    query_is("settings=delete&settings=keep", ADDON_SETTINGS_DELETE);

    query_is("", ADDON_SETTINGS_NONE);
    query_is(NULL, ADDON_SETTINGS_NONE);
    query_is("settings", ADDON_SETTINGS_NONE);
    query_is("settings=", ADDON_SETTINGS_NONE);
    query_is("settings=Keep", ADDON_SETTINGS_NONE);
    query_is("settings=keeps", ADDON_SETTINGS_NONE);
    query_is("settings=kee", ADDON_SETTINGS_NONE);
    query_is("settings=yes", ADDON_SETTINGS_NONE);
    query_is("settingsx=keep", ADDON_SETTINGS_NONE);
    query_is("xsettings=keep", ADDON_SETTINGS_NONE);
    query_is("a=1&b=2", ADDON_SETTINGS_NONE);
    query_is("settings=keep=delete", ADDON_SETTINGS_NONE);
    /* the first `settings` decides, even when it is wrong */
    query_is("settings=no&settings=keep", ADDON_SETTINGS_NONE);
}

void test_uninstall_sentences(void)
{
    TEST_ASSERT_EQUAL_STRING("id must be 1 to 15 of a-z, 0-9 and _", ADDON_ERR_ID);
    TEST_ASSERT_EQUAL_STRING("no add-on with this id", ADDON_ERR_NO_ADDON);
    TEST_ASSERT_EQUAL_STRING("no saved settings for this add-on",
                             ADDON_ERR_NO_SETTINGS);
    TEST_ASSERT_EQUAL_STRING(
        "the add-on is installed: uninstall it before deleting its settings",
        ADDON_ERR_INSTALLED);
    TEST_ASSERT_EQUAL_STRING("removed", addon_state_name(ADDON_STATE_REMOVED));
    TEST_ASSERT_TRUE(addon_id_ok("hello"));
    TEST_ASSERT_FALSE(addon_id_ok("Hello"));
    TEST_ASSERT_FALSE(addon_id_ok("abcdefghijklmnop")); /* 16 */
}

void test_leftover_pick(void)
{
    const char *sec[] = { "addon_hello", "addon_other", "net", "addon_",
                          "addon_BAD", "addon_abcdefghijklmnop", "addon_a_b",
                          "addonx_c", "addon_hell" };
    const char *dir[] = { "hello", "zzz" };
    size_t idx[16];
    size_t n = addon_leftover_pick(sec, 9, dir, 2, idx, 16);

    /* hello has its folder; "other", "a_b" and "hell" have none; a name
       that is no add-on's section is never listed */
    TEST_ASSERT_EQUAL(3, n);
    TEST_ASSERT_EQUAL(1, idx[0]);
    TEST_ASSERT_EQUAL(6, idx[1]);
    TEST_ASSERT_EQUAL(8, idx[2]);

    TEST_ASSERT_EQUAL(2, addon_leftover_pick(sec, 9, dir, 2, idx, 2));
    TEST_ASSERT_EQUAL(0, addon_leftover_pick(sec, 9, dir, 2, idx, 0));
    TEST_ASSERT_EQUAL(0, addon_leftover_pick(sec, 0, dir, 2, idx, 16));

    /* no folders at all: every addon_<id> is a leftover */
    TEST_ASSERT_EQUAL(4, addon_leftover_pick(sec, 9, NULL, 0, idx, 16));

    const char *only[] = { "addon_hello" };

    TEST_ASSERT_EQUAL(0, addon_leftover_pick(only, 1, dir, 1, idx, 16));
}

/* ---- a stored section against the manifest ----------------------------- */

typedef struct
{
    int  n;
    char key[8][16];
    char why[8][96];
} notes_t;

static void note(void *ctx, const char *key, const char *why)
{
    notes_t *t = ctx;

    if (t->n < 8)
    {
        snprintf(t->key[t->n], sizeof(t->key[0]), "%s", key);
        snprintf(t->why[t->n], sizeof(t->why[0]), "%s", why);
    }

    t->n++;
}

static addon_hooks_t hooks(void)
{
    static addon_hooks_t h;

    memset(&h, 0, sizeof(h));
    h.n_settings = 3;
    snprintf(h.setting[0].key, sizeof(h.setting[0].key), "interval_s");
    h.setting[0].type = ADDON_SET_INT;
    h.setting[0].has_min = h.setting[0].has_max = true;
    h.setting[0].min = 1;
    h.setting[0].max = 3600;
    h.setting[0].def_int = 10;
    snprintf(h.setting[1].key, sizeof(h.setting[1].key), "loud");
    h.setting[1].type = ADDON_SET_BOOL;
    h.setting[1].def_bool = true;
    snprintf(h.setting[2].key, sizeof(h.setting[2].key), "tag");
    h.setting[2].type = ADDON_SET_STRING;
    h.setting[2].max_len = 8;
    return h;
}

static int repair(const char *json, notes_t *t, cJSON **out)
{
    addon_hooks_t h = hooks();
    cJSON *o = cJSON_Parse(json);

    memset(t, 0, sizeof(*t));
    TEST_ASSERT_NOT_NULL(o);

    int n = addon_settings_repair(&h, o, note, t);

    *out = o;
    return n;
}

void test_settings_repair_clean_is_untouched(void)
{
    notes_t t;
    cJSON *o;

    /* the bounds themselves are in range; a text of exactly max_len */
    TEST_ASSERT_EQUAL(0, repair("{\"interval_s\":1,\"loud\":false,"
                                "\"tag\":\"12345678\"}", &t, &o));
    TEST_ASSERT_EQUAL(0, t.n);
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(o));
    cJSON_Delete(o);

    TEST_ASSERT_EQUAL(0, repair("{\"interval_s\":3600}", &t, &o));
    TEST_ASSERT_EQUAL(1, cJSON_GetArraySize(o));    /* a missing key is not added */
    cJSON_Delete(o);

    TEST_ASSERT_EQUAL(0, repair("{}", &t, &o));
    cJSON_Delete(o);

    /* not an object: the schema sends it to the defaults, not this */
    TEST_ASSERT_EQUAL(0, repair("[1,2]", &t, &o));
    cJSON_Delete(o);
    TEST_ASSERT_EQUAL(0, addon_settings_repair(&(addon_hooks_t){ 0 }, NULL, note,
                                               &t));
}

void test_settings_repair_drops_undeclared_keys(void)
{
    notes_t t;
    cJSON *o;

    TEST_ASSERT_EQUAL(2, repair("{\"old_key\":5,\"interval_s\":20,\"x\":\"y\"}",
                                &t, &o));
    TEST_ASSERT_EQUAL(1, cJSON_GetArraySize(o));
    TEST_ASSERT_EQUAL(20, cJSON_GetObjectItem(o, "interval_s")->valueint);
    TEST_ASSERT_EQUAL(2, t.n);
    TEST_ASSERT_EQUAL_STRING("old_key", t.key[0]);
    TEST_ASSERT_EQUAL_STRING("is not in the manifest: dropped", t.why[0]);
    TEST_ASSERT_EQUAL_STRING("x", t.key[1]);
    cJSON_Delete(o);

    /* the names are case sensitive, as the schema's */
    TEST_ASSERT_EQUAL(1, repair("{\"Interval_s\":20}", &t, &o));
    TEST_ASSERT_EQUAL(0, cJSON_GetArraySize(o));
    cJSON_Delete(o);
}

void test_settings_repair_puts_bad_values_back(void)
{
    notes_t t;
    cJSON *o;

    /* out of range at both edges, not whole, a text, a bool, null */
    static const char *const BAD_INT[] =
    {
        "0", "3601", "-5", "2.5", "\"7\"", "true", "null", "[]", "1e999",
    };

    for (size_t i = 0; i < sizeof(BAD_INT) / sizeof(BAD_INT[0]); i++)
    {
        char json[64];

        snprintf(json, sizeof(json), "{\"interval_s\":%s}", BAD_INT[i]);
        TEST_ASSERT_EQUAL_MESSAGE(1, repair(json, &t, &o), json);
        TEST_ASSERT_EQUAL_MESSAGE(10, cJSON_GetObjectItem(o, "interval_s")->valueint,
                                  json);
        TEST_ASSERT_EQUAL_STRING("interval_s", t.key[0]);
        TEST_ASSERT_EQUAL_STRING("is not a whole number from 1 to 3600: the "
                                 "default 10 is used", t.why[0]);
        cJSON_Delete(o);
    }

    TEST_ASSERT_EQUAL(1, repair("{\"loud\":1}", &t, &o));
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(o, "loud")));
    TEST_ASSERT_EQUAL_STRING("is not true or false: the default true is used",
                             t.why[0]);
    cJSON_Delete(o);

    TEST_ASSERT_EQUAL(1, repair("{\"tag\":\"123456789\"}", &t, &o));   /* 9 */
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(o, "tag")->valuestring);
    TEST_ASSERT_EQUAL_STRING("is not a text of 8 bytes at most: the default is "
                             "used", t.why[0]);
    cJSON_Delete(o);

    TEST_ASSERT_EQUAL(1, repair("{\"tag\":5}", &t, &o));
    TEST_ASSERT_TRUE(cJSON_IsString(cJSON_GetObjectItem(o, "tag")));
    cJSON_Delete(o);
}

void test_settings_repair_one_item_at_a_time(void)
{
    notes_t t;
    cJSON *o;

    /* the case the schema alone would turn into a full reset: one bad
       value among good ones keeps the good ones, one note a bad item */
    TEST_ASSERT_EQUAL(3, repair("{\"interval_s\":99999,\"loud\":false,\"tag\":"
                                "\"ok\",\"gone\":1,\"tagx\":2}", &t, &o));
    TEST_ASSERT_EQUAL(3, cJSON_GetArraySize(o));
    TEST_ASSERT_EQUAL(10, cJSON_GetObjectItem(o, "interval_s")->valueint);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(o, "loud")));
    TEST_ASSERT_EQUAL_STRING("ok", cJSON_GetObjectItem(o, "tag")->valuestring);
    TEST_ASSERT_EQUAL(3, t.n);
    TEST_ASSERT_EQUAL_STRING("interval_s", t.key[0]);
    TEST_ASSERT_EQUAL_STRING("gone", t.key[1]);
    TEST_ASSERT_EQUAL_STRING("tagx", t.key[2]);
    cJSON_Delete(o);
}

/* ---- GET /api/addons/<id>/ui (2026-12-28) ------------------------------------- */

void test_ui_route(void)
{
    route_is("/api/addons/mesh/ui", ADDON_ROUTE_UI, "mesh", "");
    route_is("/api/addons/mesh/ui?x=1", ADDON_ROUTE_UI, "mesh", "x=1");
    route_is("/api/addons/mesh/uix", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/mesh/ui/", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/mesh/ui/more", ADDON_ROUTE_BAD, "", "");
    route_is("/api/addons/mesh/UI", ADDON_ROUTE_BAD, "", "");
    /* the other tails still parse as before */
    route_is("/api/addons/mesh/settings", ADDON_ROUTE_SETTINGS, "mesh", "");
}

void test_ui_verdict(void)
{
    const char *s = NULL;

    TEST_ASSERT_EQUAL(0, addon_ui_verdict(true, true, 2600, ADDON_UI_MAX, &s));
    TEST_ASSERT_EQUAL(0, addon_ui_verdict(true, true, 0, ADDON_UI_MAX, &s));
    TEST_ASSERT_EQUAL(0, addon_ui_verdict(true, true, ADDON_UI_MAX, ADDON_UI_MAX,
                                          &s));

    TEST_ASSERT_EQUAL(413, addon_ui_verdict(true, true, ADDON_UI_MAX + 1, ADDON_UI_MAX,
                                            &s));
    TEST_ASSERT_EQUAL_STRING(ADDON_ERR_UI_BIG, s);
    /* the cap is the setting ui_max_kb: 64 KB lets a 20 KB file through */
    TEST_ASSERT_EQUAL(0, addon_ui_verdict(true, true, 20480, 64 * 1024, &s));
    TEST_ASSERT_EQUAL(413, addon_ui_verdict(true, true, 4097, 4 * 1024, &s));

    TEST_ASSERT_EQUAL(404, addon_ui_verdict(true, false, 0, ADDON_UI_MAX, &s));
    TEST_ASSERT_EQUAL_STRING("this add-on has no ui.json", s);

    TEST_ASSERT_EQUAL(404, addon_ui_verdict(false, false, 0, ADDON_UI_MAX, &s));
    TEST_ASSERT_EQUAL_STRING("no add-on with this id", s);
    /* no folder wins over a stale size */
    TEST_ASSERT_EQUAL(404, addon_ui_verdict(false, true, 99999, ADDON_UI_MAX, &s));
    TEST_ASSERT_EQUAL_STRING("no add-on with this id", s);
}
