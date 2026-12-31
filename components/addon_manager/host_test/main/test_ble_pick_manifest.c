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
 * @file test_ble_pick_manifest.c
 * @brief The device picker's manifest side (2026-12-31): the setting type
 *        ble_device with its filter and default (every refusal with its
 *        sentence), the stored value's repair, and the permission
 *        ble.connect:picked (parse, name, what it grants, the update diff and
 *        the manifest check).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_ble_pick.h"
#include "addon_manager_private.h"
#include "addon_uninstall.h"

static addon_manifest_t m;
static char err[ADDON_DETAIL_LEN];
static char doc[2048];

static esp_err_t parse_with(const char *extra)
{
    snprintf(doc, sizeof(doc), "{\"id\":\"demo\",\"version\":\"1\",%s}", extra);
    return addon_manifest_parse(doc, strlen(doc), &m, err, sizeof(err));
}

static void refused(const char *extra, const char *sentence)
{
    TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, parse_with(extra), extra);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(sentence, err, extra);
}

#define DEV(...) "\"settings\":[{\"key\":\"a\",\"type\":\"ble_device\"" __VA_ARGS__ "}]"

void test_pick_manifest_device_accepted(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(
        "\"settings\":[{\"key\":\"n\",\"type\":\"int\"},"
        "{\"key\":\"fridge\",\"type\":\"ble_device\",\"label\":\"Fridge\","
        "\"filter\":{\"name\":\"WT-\",\"uuid\":[\"1234\"]}}]"));

    const addon_hooks_t *h = &m.hooks;
    addon_uuid_t u;

    TEST_ASSERT_EQUAL(2, h->n_settings);
    TEST_ASSERT_EQUAL(ADDON_SET_BLE_DEVICE, h->setting[1].type);
    TEST_ASSERT_EQUAL(24, h->setting[1].max_len);
    TEST_ASSERT_EQUAL_STRING("Fridge", h->setting[1].label);
    TEST_ASSERT_EQUAL_STRING("", addon_setting_default_str(h, &h->setting[1]));
    TEST_ASSERT_EQUAL(1, h->n_pick);
    TEST_ASSERT_EQUAL(1, h->pick[0].setting);                   /* its place among the settings */
    TEST_ASSERT_EQUAL(3, h->pick[0].prefix_len);
    TEST_ASSERT_EQUAL_STRING("WT-", h->pick[0].prefix);
    TEST_ASSERT_EQUAL(1, h->pick[0].n_uuids);
    TEST_ASSERT_TRUE(addon_uuid_parse("1234", &u));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(u.b, h->pick[0].uuid[0], 16);
    TEST_ASSERT_TRUE(addon_set_is_text(h->setting[1].type));
    TEST_ASSERT_TRUE(addon_set_is_text(ADDON_SET_STRING));
    TEST_ASSERT_FALSE(addon_set_is_text(ADDON_SET_INT));

    /* its text is counted like a string's */
    TEST_ASSERT_EQUAL(25, addon_settings_text_size(h));
}

void test_pick_manifest_filter_forms(void)
{
    /* a UUID as a text, a long UUID, the member order, an empty filter */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"filter\":{\"uuid\":\"FFF0\"}")));
    TEST_ASSERT_EQUAL(1, m.hooks.pick[0].n_uuids);
    TEST_ASSERT_EQUAL(0, m.hooks.pick[0].prefix_len);

    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"filter\":{}")));
    TEST_ASSERT_EQUAL(1, m.hooks.n_pick);
    TEST_ASSERT_EQUAL(0, m.hooks.pick[0].n_uuids);
    TEST_ASSERT_EQUAL(0, m.hooks.pick[0].prefix_len);

    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV("")));              /* no filter: every device */
    TEST_ASSERT_EQUAL(1, m.hooks.n_pick);

    /* the member order does not matter; a filter before the key */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(
        "\"settings\":[{\"filter\":{\"name\":\"ab\","
        "\"uuid\":[\"0000fff0-0000-1000-8000-00805f9b34fb\",\"abcd\"]},"
        "\"key\":\"a\",\"type\":\"ble_device\"}]"));
    TEST_ASSERT_EQUAL(2, m.hooks.pick[0].n_uuids);
    TEST_ASSERT_EQUAL_STRING("ab", m.hooks.pick[0].prefix);

    /* the largest filter: a name of 15 and 4 UUIDs */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(
        ",\"filter\":{\"name\":\"123456789012345\",\"uuid\":"
        "[\"0001\",\"0002\",\"0003\",\"0004\"]}")));
    TEST_ASSERT_EQUAL(15, m.hooks.pick[0].prefix_len);
    TEST_ASSERT_EQUAL(4, m.hooks.pick[0].n_uuids);
}

void test_pick_manifest_device_defaults(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"default\":\"\"")));
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"default\":\"AA:BB:CC:00:00:01\"")));
    TEST_ASSERT_EQUAL_STRING("AA:BB:CC:00:00:01",
                             addon_setting_default_str(&m.hooks, &m.hooks.setting[0]));
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"default\":\"aa:bb:cc:00:00:01 random\"")));
    TEST_ASSERT_EQUAL_STRING("aa:bb:cc:00:00:01 random",
                             addon_setting_default_str(&m.hooks, &m.hooks.setting[0]));

    addon_setval_t v;
    char text[ADDON_SET_DEV_LEN + 1];

    v.s = text;
    addon_setval_default(&m.hooks, &m.hooks.setting[0], &v);
    TEST_ASSERT_EQUAL_STRING("aa:bb:cc:00:00:01 random", text);

    static const char *const SENT =
        "setting a: its default must be an address like aa:bb:cc:dd:ee:ff, or empty";

    refused(DEV(",\"default\":\"fridge\""), SENT);
    refused(DEV(",\"default\":\"aa:bb:cc:00:00:01 public \""), SENT);
    refused(DEV(",\"default\":\"aa:bb:cc:00:00\""), SENT);
    refused(DEV(",\"default\":5"), "setting a: its default must be a text");
    refused(DEV(",\"default\":true"), "setting a: its default must be a text");
}

void test_pick_manifest_device_refusals(void)
{
    refused(DEV(",\"max_len\":24"), "setting a: a ble_device setting takes no max_len");
    refused(DEV(",\"max_len\":\"x\""), "setting a: a ble_device setting takes no max_len");
    refused(DEV(",\"min\":1"), "setting a: min and max are for numbers");
    refused(DEV(",\"max\":9"), "setting a: min and max are for numbers");

    static const char *const SHAPE = "setting a: its filter must be an object with name and uuid";
    static const char *const NAME = "setting a: its filter name must be 1 to 15 characters";
    static const char *const UUID =
        "setting a: its filter uuid must be a UUID or a list of 1 to 4 UUIDs";

    refused(DEV(",\"filter\":\"WT-\""), SHAPE);
    refused(DEV(",\"filter\":[1]"), SHAPE);
    refused(DEV(",\"filter\":null"), SHAPE);

    /* a member other than name and uuid is refused (a typo fails closed) */
    static const char *const KEYS = "setting a: its filter takes only name and uuid";

    refused(DEV(",\"filter\":{\"nane\":\"WT-\"}"), KEYS);
    refused(DEV(",\"filter\":{\"x\":[1,{\"y\":2}],\"name\":\"ab\"}"), KEYS);
    refused(DEV(",\"filter\":{\"uuids\":[\"1234\"]}"), KEYS);
    refused(DEV(",\"filter\":{\"name\":\"\"}"), NAME);
    refused(DEV(",\"filter\":{\"name\":\"1234567890123456\"}"), NAME);
    refused(DEV(",\"filter\":{\"name\":5}"), NAME);
    refused(DEV(",\"filter\":{\"name\":[\"a\"]}"), NAME);
    refused(DEV(",\"filter\":{\"uuid\":\"12\"}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":\"zzzz\"}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":[]}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":5}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":[5]}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":[\"0001\",\"0002\",\"0003\",\"0004\",\"0005\"]}"), UUID);
    refused(DEV(",\"filter\":{\"uuid\":[\"0001\",\"bad\"]}"), UUID);

    /* a filter is for ble_device only */
    static const char *const ONLY = "setting a: only a ble_device setting takes a filter";

    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"filter\":{}}]", ONLY);
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\",\"filter\":{}}]", ONLY);
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"string\",\"filter\":{\"name\":\"x\"}}]", ONLY);
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"float\",\"filter\":{}}]",
            "setting a: its type must be int, bool, string or ble_device");

    refused("\"settings\":[{\"key\":\"a\",\"type\":\"ble_devices\"}]",
            "setting a: its type must be int, bool, string or ble_device");
    refused("\"settings\":[{\"key\":\"a\"}]",
            "setting a needs a type (int, bool, string or ble_device)");
}

void test_pick_manifest_device_limit(void)
{
    char s[600];
    size_t n = (size_t)snprintf(s, sizeof(s), "\"settings\":[");

    for (int i = 0; i < ADDON_PICK_PER_ADDON; i++)
    {
        n += (size_t)snprintf(s + n, sizeof(s) - n,
                              "%s{\"key\":\"d%d\",\"type\":\"ble_device\"}", i ? "," : "", i);
    }

    snprintf(s + n, sizeof(s) - n, "]");
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(s));
    TEST_ASSERT_EQUAL(4, m.hooks.n_pick);
    TEST_ASSERT_EQUAL(3, m.hooks.pick[3].setting);
    TEST_ASSERT_EQUAL(0, addon_pick_find(&m.hooks, "d0"));
    TEST_ASSERT_EQUAL(3, addon_pick_find(&m.hooks, "d3"));
    TEST_ASSERT_EQUAL(-1, addon_pick_find(&m.hooks, "d4"));
    TEST_ASSERT_EQUAL(-1, addon_pick_find(&m.hooks, ""));

    snprintf(s + n, sizeof(s) - n, ",{\"key\":\"d4\",\"type\":\"ble_device\"}]");
    refused(s, "settings: at most 4 of type ble_device");

    /* a string setting of the same key is no device */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(
        "\"settings\":[{\"key\":\"s\",\"type\":\"string\"},{\"key\":\"d\","
        "\"type\":\"ble_device\"}]"));
    TEST_ASSERT_EQUAL(-1, addon_pick_find(&m.hooks, "s"));
    TEST_ASSERT_EQUAL(0, addon_pick_find(&m.hooks, "d"));
    TEST_ASSERT_EQUAL(1, m.hooks.pick[0].setting);
}

static void nop(void *ctx, const char *key, const char *why)
{
    (void)ctx;
    (void)key;
    (void)why;
}

void test_pick_settings_repair_device(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(DEV(",\"default\":\"aa:bb:cc:00:00:09\"")));

    static const char *const GOOD[] = { "", "aa:bb:cc:00:00:01", "AA:BB:CC:00:00:01 random" };

    for (size_t i = 0; i < sizeof(GOOD) / sizeof(GOOD[0]); i++)
    {
        char json[96];

        snprintf(json, sizeof(json), "{\"a\":\"%s\"}", GOOD[i]);

        cJSON *o = cJSON_Parse(json);

        TEST_ASSERT_EQUAL_MESSAGE(0, addon_settings_repair(&m.hooks, o, nop, NULL), json);
        cJSON_Delete(o);
    }

    static const char *const BAD[] =
    {
        "\"junk\"", "\"aa:bb:cc:00:00:01 static\"", "5", "null",
        "\"aa:bb:cc:00:00:01 random and more\"",
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        char json[96];

        snprintf(json, sizeof(json), "{\"a\":%s}", BAD[i]);

        cJSON *o = cJSON_Parse(json);

        TEST_ASSERT_EQUAL_MESSAGE(1, addon_settings_repair(&m.hooks, o, nop, NULL), json);
        TEST_ASSERT_EQUAL_STRING_MESSAGE("aa:bb:cc:00:00:09",
                                         cJSON_GetObjectItem(o, "a")->valuestring, json);
        cJSON_Delete(o);
    }
}

/* ---- the permission -------------------------------------------------------------------------- */

#define LIST(...) ((const char *const[]){ __VA_ARGS__ })
#define COUNT(...) (sizeof(LIST(__VA_ARGS__)) / sizeof(char *))

static addon_perms_t perms(const char *const *names, size_t n)
{
    addon_perms_t p;
    char why[96];

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(names, n, &p, why, sizeof(why)));
    return p;
}

#define P(...) perms(LIST(__VA_ARGS__), COUNT(__VA_ARGS__))

void test_pick_permission_word(void)
{
    addon_perms_t p = P("ble.connect:picked");
    char name[40];
    char why[96];

    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_BLE_PICKED, p.bits);
    TEST_ASSERT_EQUAL_HEX16(1u << 12, ADDON_PERM_BLE_PICKED);
    TEST_ASSERT_TRUE(addon_perm_ble_connect_ok(&p));            /* the ble module works unchanged */
    TEST_ASSERT_TRUE(addon_perm_ble_state_ok(&p));
    TEST_ASSERT_FALSE(addon_perm_ble_scan_ok(&p));
    TEST_ASSERT_TRUE(addon_perm_ble_picked_only(&p));
    TEST_ASSERT_TRUE(addon_perm_name(&p, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.connect:picked", name);
    TEST_ASSERT_FALSE(addon_perm_name(&p, 1, name, sizeof(name)));

    addon_perms_t c = P("ble.connect");

    TEST_ASSERT_FALSE(addon_perm_ble_picked_only(&c));
    TEST_ASSERT_TRUE(addon_perm_ble_connect_ok(&c));

    addon_perms_t both = P("ble.connect:picked", "ble.connect");

    TEST_ASSERT_FALSE(addon_perm_ble_picked_only(&both));       /* plain connect wins */
    TEST_ASSERT_FALSE(addon_perm_ble_picked_only(NULL));
    TEST_ASSERT_FALSE(addon_perm_ble_picked_only(&(addon_perms_t){ 0 }));
    TEST_ASSERT_FALSE(addon_perm_ble_connect_ok(&(addon_perms_t){ .bits = ADDON_PERM_BLE_STATE }));

    /* a typo still fails closed */
    addon_perms_t o;

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(LIST("ble.connect:pick"), 1, &o, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("permission \"ble.connect:pick\" is not known", why);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(LIST("ble.connect:Picked"), 1, &o, why,
                                                sizeof(why)));
}

void test_pick_permission_update_diff(void)
{
    char out[96];
    addon_perms_t picked = P("ble.connect:picked");
    addon_perms_t conn = P("ble.connect");
    addon_perms_t state = P("ble.state");
    addon_perms_t none = { 0 };

    /* a plain ble.connect covers the picked one, not the reverse */
    TEST_ASSERT_EQUAL_UINT(0, addon_manager_perms_added(&conn, &picked, out, sizeof(out)));
    TEST_ASSERT_EQUAL_UINT(1, addon_manager_perms_added(&picked, &conn, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect", out);
    TEST_ASSERT_EQUAL_UINT(0, addon_manager_perms_added(&picked, &picked, out, sizeof(out)));

    /* from nothing or from ble.state, the new word is named, ble.state is not */
    TEST_ASSERT_EQUAL_UINT(1, addon_manager_perms_added(&none, &picked, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect:picked", out);
    TEST_ASSERT_EQUAL_UINT(1, addon_manager_perms_added(&state, &picked, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect:picked", out);

    /* ble.state is part of the picked word */
    TEST_ASSERT_EQUAL_UINT(0, addon_manager_perms_added(&picked, &state, out, sizeof(out)));
    addon_perms_t both = P("ble.state", "ble.connect:picked");

    TEST_ASSERT_EQUAL_UINT(1, addon_manager_perms_added(&none, &both, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("ble.connect:picked", out);
    TEST_ASSERT_EQUAL_UINT(0, addon_manager_perms_added(&both, &picked, out, sizeof(out)));
}

void test_pick_permission_manifest_check(void)
{
    refused("\"permissions\":[\"ble.connect:picked\"]",
            "the permission ble.connect:picked needs a setting of type ble_device");
    refused("\"permissions\":[\"ble.connect:picked\"],"
            "\"settings\":[{\"key\":\"a\",\"type\":\"string\"}]",
            "the permission ble.connect:picked needs a setting of type ble_device");

    TEST_ASSERT_EQUAL(ESP_OK, parse_with("\"permissions\":[\"ble.connect:picked\"],"
                                         "\"settings\":[{\"key\":\"a\",\"type\":\"ble_device\"}]"));
    TEST_ASSERT_TRUE(addon_perm_ble_picked_only(&m.perms));

    /* the manifest's ble block says the same as the permission */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with("\"permissions\":[\"ble.connect:picked\"],"
                                         "\"ble\":{\"connect\":\"lease\"},"
                                         "\"settings\":[{\"key\":\"a\",\"type\":\"ble_device\"}]"));
    refused("\"permissions\":[\"ble.connect:picked\"],\"ble\":{\"connect\":\"none\"},"
            "\"settings\":[{\"key\":\"a\",\"type\":\"ble_device\"}]",
            "ble.connect is \"none\" but the permission ble.connect is asked for");
    refused("\"ble\":{\"connect\":\"long\"}",
            "ble.connect is \"long\" but the permission ble.connect is not asked for");
}
