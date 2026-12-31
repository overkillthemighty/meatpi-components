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
 * @file test_list.c
 * @brief The release list's parse: the worked example read back field by
 *        field, unknown keys ignored, every refusal of the document with
 *        its code and sentence, every malformed release dropped on its own
 *        (and counted), the permission rules, the id rules, the text fields
 *        and the order. The bounds are in test_list_bounds.c.
 */
#include <stdio.h>
#include <string.h>

#include "test_fixture.h"

#define P4 "[\"serial\",\"publish\",\"store\",\"values.read\"]"

void test_list_worked_example(void)
{
    static const char EX[] = LIST("wican_pro",
        ADDON("meshtastic",
              REL("0.1.5", "alfa", "6.0.0-beta.1928", "false", P4, "") ","
              REL("0.1.4", "beta", "6.0.0", "true", NO_PERMS,
                  ",\"yank_reason\":\"boot loop with a card\"")) ","
        ADDON("ridgid", REL("0.1.1", "stable", "6.0.0", "false", NO_PERMS, "")));

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(EX));
    TEST_ASSERT_EQUAL_STRING("wican_pro", g_list.device_type);
    TEST_ASSERT_EQUAL_STRING("2026-12-30T22:00:00Z", g_list.updated);
    TEST_ASSERT_EQUAL(2, g_list.n_addons);
    TEST_ASSERT_EQUAL(3, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
    TEST_ASSERT_EQUAL(0, g_list.skipped_addons);

    const adu_addon_t *a = adu_list_find(&g_list, "meshtastic");

    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL_STRING("Name of meshtastic", a->name);
    TEST_ASSERT_EQUAL_STRING("About meshtastic.", a->summary);
    TEST_ASSERT_EQUAL_STRING("https://example.org/meshtastic", a->homepage);
    TEST_ASSERT_EQUAL(2, a->n);

    const adu_release_t *r = adu_list_release(&g_list, a, 0);

    TEST_ASSERT_EQUAL_STRING("0.1.5", r->version);
    TEST_ASSERT_EQUAL(ADU_CH_ALFA, r->channel);
    TEST_ASSERT_FALSE(r->yanked);
    TEST_ASSERT_EQUAL_STRING("2026-12-30", r->date);
    TEST_ASSERT_EQUAL_STRING("Release 0.1.5.", r->summary);
    TEST_ASSERT_EQUAL_STRING("wican_pro/addons/notes/x/0.1.5.md", r->notes);
    TEST_ASSERT_EQUAL_STRING("6.0.0-beta.1928", r->min_fw);
    TEST_ASSERT_EQUAL_STRING("https://github.com/o/r/releases/download/x/x.wca", r->url);
    TEST_ASSERT_EQUAL(71680, r->size);
    TEST_ASSERT_EQUAL_STRING(SHA, r->sha256);
    TEST_ASSERT_EQUAL(192, r->psram_kb);
    TEST_ASSERT_EQUAL(1024, r->sd_kb);
    TEST_ASSERT_EQUAL_STRING("normal", r->cpu);
    TEST_ASSERT_TRUE(r->perms.serial_any);
    TEST_ASSERT_TRUE((r->perms.bits & ADDON_PERM_SERIAL) != 0);
    TEST_ASSERT_TRUE((r->perms.bits & ADDON_PERM_PUBLISH) != 0);
    TEST_ASSERT_TRUE((r->perms.bits & ADDON_PERM_STORE) != 0);
    TEST_ASSERT_TRUE((r->perms.bits & ADDON_PERM_VALUES_READ) != 0);
    TEST_ASSERT_FALSE((r->perms.bits & ADDON_PERM_SD) != 0);

    r = adu_list_release(&g_list, a, 1);
    TEST_ASSERT_EQUAL_STRING("0.1.4", r->version);
    TEST_ASSERT_EQUAL(ADU_CH_BETA, r->channel);
    TEST_ASSERT_TRUE(r->yanked);
    TEST_ASSERT_EQUAL_STRING("boot loop with a card", r->yank_reason);
    TEST_ASSERT_EQUAL(0, r->perms.bits);
    TEST_ASSERT_NULL(adu_list_release(&g_list, a, 2));
    TEST_ASSERT_NULL(adu_list_release(&g_list, NULL, 0));

    a = adu_list_find(&g_list, "ridgid");
    TEST_ASSERT_NOT_NULL(a);
    TEST_ASSERT_EQUAL(1, a->n);
    TEST_ASSERT_NULL(adu_list_find(&g_list, "switchbot"));
    TEST_ASSERT_NULL(adu_list_find(&g_list, NULL));
    TEST_ASSERT_NOT_NULL(find_rel("ridgid", "0.1.1"));
    TEST_ASSERT_NULL(find_rel("ridgid", "0.1.2"));
}

void test_list_unknown_keys_ignored(void)
{
    static const char DOC[] =
        "{\"future\":{\"x\":[1,2,{\"y\":null}]},\"schema\":1,\"kind\":\"addons\","
        "\"device_type\":\"wican_pro\",\"catalog\":true,\"addons\":["
        "{\"id\":\"a\",\"colour\":\"red\",\"releases\":["
        "{\"version\":\"1.0.0\",\"channel\":\"stable\",\"min_fw\":\"6.0.0\","
        "\"permissions\":[],\"signature\":{\"alg\":\"ed25519\"},"
        "\"package\":{\"url\":\"https://h/a.wca\",\"size\":10,\"sha256\":\"" SHA "\","
        "\"sig\":\"x\",\"mirror\":\"https://m/a.wca\"},"
        "\"resources\":{\"psram_kb\":1,\"future\":2},\"yanked\":false,\"x\":[1]}]}]}";

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(DOC));
    TEST_ASSERT_EQUAL(1, g_list.n_addons);
    TEST_ASSERT_EQUAL(1, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
    TEST_ASSERT_EQUAL_STRING("https://h/a.wca", find_rel("a", "1.0.0")->url);
}

static adu_parse_rc_t parse_why(const char *json, char *why, size_t cap)
{
    return adu_list_parse(json, (json != NULL) ? strlen(json) : 0, "wican_pro",
                          &g_list, why, cap);
}

void test_list_refusals(void)
{
    char why[64];

    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why("", why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("empty", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(NULL, why, sizeof(why)));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why("not json at all", why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("not a JSON object", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why("[]", why, sizeof(why)));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why("{\"schema\":1", why, sizeof(why)));

    /* schema 1 and kind "addons" are required */
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":2,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[]}",
        why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("schema is not 1", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":\"1\",\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[]}",
        why, sizeof(why)));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[]}",
        why, sizeof(why)));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":1,\"kind\":\"firmware\",\"device_type\":\"wican_pro\",\"addons\":[]}",
        why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("kind is not addons", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":1,\"device_type\":\"wican_pro\",\"addons\":[]}", why, sizeof(why)));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":1,\"kind\":\"addons\",\"addons\":[]}", why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("no device_type", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\"}", why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("no addons array", why);
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, parse_why(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":{}}",
        why, sizeof(why)));

    /* a list with no add-ons is a list: ok, empty */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_why(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[]}",
        why, sizeof(why)));
    TEST_ASSERT_EQUAL(0, g_list.n_addons);
    TEST_ASSERT_EQUAL_STRING("", why);

    /* the reason is optional */
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, adu_list_parse("x", 1, "wican_pro", &g_list, NULL, 0));
}

void test_list_wrong_device(void)
{
    char why[64];
    static const char DOC[] = LIST("espnetlink", ADDON("a", REL("1.0.0", "stable", "6.0.0",
                                                                "false", NO_PERMS, "")));

    TEST_ASSERT_EQUAL(ADU_PARSE_WRONG_DEVICE, parse_why(DOC, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("the list is for espnetlink", why);
    TEST_ASSERT_EQUAL(0, g_list.n_addons);          /* nothing of it is kept */
    TEST_ASSERT_EQUAL_STRING("list_wrong_device", adu_parse_code(ADU_PARSE_WRONG_DEVICE));
    TEST_ASSERT_EQUAL(ADU_PARSE_WRONG_DEVICE,
                      adu_list_parse(DOC, strlen(DOC), NULL, &g_list, why, sizeof(why)));
}

/* ---- one malformed release at a time ----------------------------------------------- */

#define GOOD_ONE REL("1.0.0", "stable", "6.0.0", "false", NO_PERMS, "")
#define BAD_ONE  REL("2.0.0", "stable", "6.0.0", "false", NO_PERMS, "")

/** The bad release with @p from replaced by @p to, next to a good one: the
 *  list parses, the good one is kept and exactly one release is dropped. */
static void drops(const char *from, const char *to)
{
    static char bad[4096];
    static char doc[8192];
    const char *at = strstr(BAD_ONE, from);
    char msg[160];

    snprintf(msg, sizeof(msg), "replace %.40s with %.40s", from, to);
    TEST_ASSERT_NOT_NULL_MESSAGE(at, msg);
    snprintf(bad, sizeof(bad), "%.*s%s%s", (int)(at - BAD_ONE), BAD_ONE, to,
             at + strlen(from));
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\","
             "\"addons\":[{\"id\":\"a\",\"releases\":[%s,%s]}]}", GOOD_ONE, bad);
    TEST_ASSERT_EQUAL_MESSAGE(ADU_PARSE_OK, parse_list(doc), msg);
    TEST_ASSERT_EQUAL_MESSAGE(1, g_list.n_addons, msg);
    TEST_ASSERT_EQUAL_MESSAGE(1, g_list.addon[0].n, msg);
    TEST_ASSERT_EQUAL_MESSAGE(1, g_list.dropped, msg);
    TEST_ASSERT_EQUAL_STRING_MESSAGE("1.0.0", g_list.rel[0].version, msg);
}

void test_list_drops_each_malformed_release(void)
{
    /* the package address: https only, and it must fit */
    drops("https://github.com", "http://github.com");
    drops("https://github.com", "ftp://github.com");
    drops("https://github.com", "HTTPS://github.com");
    drops("https://github.com/o/r/releases/download/x/x.wca", "https:///x.wca");
    drops("\"url\":\"https://github.com/o/r/releases/download/x/x.wca\"", "\"url\":7");
    drops("\"url\":", "\"urlx\":");
    drops("https://github.com/o/r/releases/download/x/x.wca",
          "https://github.com/aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa"
          "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa.wca");
    drops("https://github.com/o/r/releases/download/x/x.wca",
          "https://github.com/a b.wca");                          /* a space */
    /* the size: 1 .. the package cap, a whole number */
    drops("\"size\":71680", "\"size\":0");
    drops("\"size\":71680", "\"size\":-5");
    drops("\"size\":71680", "\"size\":204801");
    drops("\"size\":71680", "\"size\":4294967296");
    drops("\"size\":71680", "\"size\":1.5");
    drops("\"size\":71680", "\"size\":\"71680\"");
    drops("\"size\":71680", "\"size\":null");
    drops("\"size\":71680,", "");
    /* the digest: 64 lowercase hex digits */
    drops(SHA, "0011223344556677889900aabbccddeeff0011223344556677889900aabbcc");
    drops(SHA, "0011223344556677889900aabbccddeeff0011223344556677889900aabbccddee");
    drops(SHA, "0011223344556677889900AABBCCDDEEFF0011223344556677889900aabbccdd");
    drops(SHA, "0011223344556677889900aabbccddeeff0011223344556677889900aabbccdz");
    drops(SHA, "");
    drops("\"sha256\":\"" SHA "\"", "\"sha256\":12345");
    drops("\"sha256\":", "\"sha257\":");
    drops("\"package\":", "\"packages\":");
    drops(PKG("71680"), "\"package\":null");
    drops(PKG("71680"), "\"package\":\"x.wca\"");
    /* the version: the strict grammar, at most 15 characters */
    drops("\"version\":\"2.0.0\"", "\"version\":\"02.0.0\"");
    drops("\"version\":\"2.0.0\"", "\"version\":\"v2.0.0\"");
    drops("\"version\":\"2.0.0\"", "\"version\":\"2.0\"");
    drops("\"version\":\"2.0.0\"", "\"version\":\"2.0.0-rc.1\"");
    drops("\"version\":\"2.0.0\"", "\"version\":\"2.0.0-beta\"");
    drops("\"version\":\"2.0.0\"", "\"version\":\"100.10.10-beta.1\"");   /* 16 characters */
    drops("\"version\":\"2.0.0\"", "\"version\":\"10000.10000.10000\"");
    drops("\"version\":\"2.0.0\"", "\"version\":2");
    drops("\"version\":\"2.0.0\"", "\"versions\":\"2.0.0\"");
    /* the channel: stable, beta or alfa */
    drops("\"channel\":\"stable\"", "\"channel\":\"nightly\"");
    drops("\"channel\":\"stable\"", "\"channel\":\"Stable\"");
    drops("\"channel\":\"stable\"", "\"channel\":\"\"");
    drops("\"channel\":\"stable\"", "\"channel\":1");
    drops("\"channel\":\"stable\",", "");
    /* min_fw: a bare version when there is one */
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":\"6.0\"");
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":\">=6.0.0\"");
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":\"6.0.0-rc.1\"");
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":\"v6.0.0\"");
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":6");
    drops("\"min_fw\":\"6.0.0\"", "\"min_fw\":\"6.0.0-beta.1928-3-gabc1234\"");
    /* a yank that is not understood is not ignored */
    drops("\"yanked\":false", "\"yanked\":\"no\"");
    drops("\"yanked\":false", "\"yanked\":0");
    drops("\"yanked\":false", "\"yanked\":[]");
}

#define FMT "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\"," \
    "\"addons\":[{\"id\":\"a\",\"releases\":[%s]}]}"

void test_list_release_field_edges(void)
{
    static char doc[8192];

    /* a release that names no firmware: min_fw absent, empty or null */
    snprintf(doc, sizeof(doc), FMT,
             "{\"version\":\"1.0.0\",\"channel\":\"stable\"," PKG("10") "},"
             "{\"version\":\"1.0.1\",\"channel\":\"stable\",\"min_fw\":\"\"," PKG("10") "},"
             "{\"version\":\"1.0.2\",\"channel\":\"stable\",\"min_fw\":null," PKG("10") "}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(3, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
    TEST_ASSERT_EQUAL_STRING("", find_rel("a", "1.0.0")->min_fw);
    TEST_ASSERT_EQUAL_STRING("", find_rel("a", "1.0.1")->min_fw);
    TEST_ASSERT_EQUAL_STRING("", find_rel("a", "1.0.2")->min_fw);
    TEST_ASSERT_FALSE(find_rel("a", "1.0.0")->yanked);          /* absent: not withdrawn */
    TEST_ASSERT_EQUAL(0, find_rel("a", "1.0.0")->perms.bits);   /* absent: none */
    TEST_ASSERT_EQUAL(0, find_rel("a", "1.0.0")->psram_kb);
    TEST_ASSERT_EQUAL_STRING("", find_rel("a", "1.0.0")->cpu);

    /* the size bounds are inclusive; a 15 character version is the longest */
    snprintf(doc, sizeof(doc), FMT,
             "{\"version\":\"10.10.10-beta.1\",\"channel\":\"beta\",\"yanked\":null,"
             "\"package\":{\"url\":\"https://h/a\",\"size\":204800,\"sha256\":\"" SHA "\"}},"
             "{\"version\":\"1.0.0\",\"channel\":\"alfa\","
             "\"package\":{\"url\":\"https://h/a\",\"size\":1,\"sha256\":\"" SHA "\"}}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(2, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
    TEST_ASSERT_EQUAL(204800, find_rel("a", "10.10.10-beta.1")->size);
    TEST_ASSERT_EQUAL(1, find_rel("a", "1.0.0")->size);

    /* the parts for people: a bad value is left out, the release stays */
    snprintf(doc, sizeof(doc), FMT,
             "{\"version\":\"1.0.0\",\"channel\":\"stable\",\"date\":\"30-12-2026\","
             "\"notes\":\"a b.md\",\"summary\":7,\"yank_reason\":false,"
             "\"resources\":{\"psram_kb\":\"big\",\"sd_kb\":-1,\"cpu\":\"turbo\"}," PKG("10") "},"
             "{\"version\":\"1.0.1\",\"channel\":\"stable\",\"date\":\"2026-12-30\","
             "\"notes\":\"https://other.example/n.md\",\"resources\":{\"psram_kb\":65535,"
             "\"sd_kb\":2147483647,\"cpu\":\"low\"}," PKG("10") "},"
             "{\"version\":\"1.0.2\",\"channel\":\"stable\",\"resources\":[1]," PKG("10") "}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(3, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);

    const adu_release_t *r = find_rel("a", "1.0.0");

    TEST_ASSERT_EQUAL_STRING("", r->date);
    TEST_ASSERT_EQUAL_STRING("", r->notes);
    TEST_ASSERT_EQUAL_STRING("", r->summary);
    TEST_ASSERT_EQUAL_STRING("", r->yank_reason);
    TEST_ASSERT_EQUAL(0, r->psram_kb);
    TEST_ASSERT_EQUAL(0, r->sd_kb);
    TEST_ASSERT_EQUAL_STRING("", r->cpu);
    r = find_rel("a", "1.0.1");
    TEST_ASSERT_EQUAL_STRING("https://other.example/n.md", r->notes);
    TEST_ASSERT_EQUAL(65535, r->psram_kb);
    TEST_ASSERT_EQUAL(2147483647U, r->sd_kb);
    TEST_ASSERT_EQUAL_STRING("low", r->cpu);
    TEST_ASSERT_EQUAL(0, find_rel("a", "1.0.2")->psram_kb);

    /* an entry that is not an object is dropped too */
    snprintf(doc, sizeof(doc), FMT,
             "1,\"x\",null,[]," "{\"version\":\"1.0.0\",\"channel\":\"stable\"," PKG("10") "}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(1, g_list.n_rel);
    TEST_ASSERT_EQUAL(4, g_list.dropped);

    /* an add-on without a releases array is listed, with none */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\","
        "\"addons\":[{\"id\":\"a\"},{\"id\":\"b\",\"releases\":{}}]}"));
    TEST_ASSERT_EQUAL(2, g_list.n_addons);
    TEST_ASSERT_EQUAL(0, g_list.addon[0].n);
    TEST_ASSERT_EQUAL(0, g_list.addon[1].n);
    TEST_ASSERT_EQUAL(0, g_list.dropped);
}

void test_list_permissions(void)
{
    /* an unknown name drops the release: it fails closed */
    drops("\"permissions\":[]", "\"permissions\":[\"teleport\"]");
    drops("\"permissions\":[]", "\"permissions\":[\"serial\",\"teleport\"]");
    drops("\"permissions\":[]", "\"permissions\":[\"Serial\"]");
    drops("\"permissions\":[]", "\"permissions\":[\"\"]");
    drops("\"permissions\":[]", "\"permissions\":[\"serial:0001:0001\",\"serial:0002:0002\","
          "\"serial:0003:0003\",\"serial:0004:0004\",\"serial:0005:0005\"]");  /* a fifth id */
    drops("\"permissions\":[]", "\"permissions\":[\"values.reading.a.name.that.is.too.long\"]");
    drops("\"permissions\":[]", "\"permissions\":[1]");
    drops("\"permissions\":[]", "\"permissions\":[null]");
    drops("\"permissions\":[]", "\"permissions\":\"serial\"");
    drops("\"permissions\":[]", "\"permissions\":{\"serial\":true}");
    /* more than 12 names */
    drops("\"permissions\":[]",
          "\"permissions\":[\"serial:0001:0001\",\"serial:0002:0002\",\"serial:0003:0003\","
          "\"serial:0004:0004\",\"values.read\",\"events.read\",\"store\",\"secrets\","
          "\"logger\",\"sd\",\"publish\",\"ble.state\",\"ble.scan\"]");

    /* twelve names are the most; absent and null mean none */
    static const char TWELVE[] = LIST("wican_pro", ADDON("a",
        REL("1.0.0", "stable", "6.0.0", "false",
            "[\"serial:0001:0001\",\"serial:0002:0002\",\"serial:0003:0003\","
            "\"serial:0004:0004\",\"values.read\",\"events.read\",\"store\",\"secrets\","
            "\"logger\",\"sd\",\"publish\",\"ble.state\"]", "")));

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(TWELVE));
    TEST_ASSERT_EQUAL(1, g_list.n_rel);
    TEST_ASSERT_EQUAL(0, g_list.dropped);

    const adu_release_t *r = find_rel("a", "1.0.0");

    TEST_ASSERT_EQUAL(4, r->perms.n_serial);
    TEST_ASSERT_FALSE(r->perms.serial_any);
    TEST_ASSERT_EQUAL(0x0001, r->perms.vid[0]);
    TEST_ASSERT_TRUE((r->perms.bits & ADDON_PERM_SECRETS) != 0);

    /* what addon_manager reads from the names is what the release holds: a
       release's added permissions against none are all of them */
    addon_perms_t none;
    char names[200];

    memset(&none, 0, sizeof(none));
    TEST_ASSERT_EQUAL(12, addon_manager_perms_added(&none, &r->perms, names, sizeof(names)));

    /* ble.scan includes ble.state: the release holds both, names one */
    static const char BLE[] = LIST("wican_pro", ADDON("a",
        REL("1.0.0", "stable", "6.0.0", "false", "[\"ble.scan\"]", "")));

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(BLE));
    TEST_ASSERT_TRUE((find_rel("a", "1.0.0")->perms.bits & ADDON_PERM_BLE_SCAN) != 0);
    TEST_ASSERT_EQUAL(1, addon_manager_perms_added(&none, &find_rel("a", "1.0.0")->perms,
                                                   names, sizeof(names)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", names);
}

void test_list_ids(void)
{
    static char doc[8192];

    /* the id rule: 1 to 15 of a-z 0-9 _ ; a bad one skips the add-on, a repeat
       too (the first wins) */
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":["
             "{\"id\":\"Mesh\"},{\"id\":\"mesh-tastic\"},{\"id\":\"\"},"
             "{\"id\":\"abcdefghijklmnop\"},{\"id\":\"a b\"},{\"id\":7},{\"name\":\"x\"},"
             "5,null,\"str\","
             "{\"id\":\"a\"},{\"id\":\"abcdefghijklmno\"},{\"id\":\"9lives\"},{\"id\":\"_x\"}]}");
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(4, g_list.n_addons);
    TEST_ASSERT_EQUAL(10, g_list.skipped_addons);
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "a"));
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "abcdefghijklmno"));       /* 15 characters */
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "9lives"));
    TEST_ASSERT_NOT_NULL(adu_list_find(&g_list, "_x"));
    TEST_ASSERT_NULL(adu_list_find(&g_list, "Mesh"));

    /* a duplicate id: the first wins, its releases and nothing of the second's */
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[%s,%s]}",
             ADDON("a", REL("1.0.0", "stable", "6.0.0", "false", NO_PERMS, "")),
             ADDON("a", REL("2.0.0", "stable", "6.0.0", "false", NO_PERMS, "")));
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(1, g_list.n_addons);
    TEST_ASSERT_EQUAL(1, g_list.skipped_addons);
    TEST_ASSERT_NOT_NULL(find_rel("a", "1.0.0"));
    TEST_ASSERT_NULL(find_rel("a", "2.0.0"));
    TEST_ASSERT_EQUAL(0, g_list.dropped);

    /* the same version twice in one add-on: the first wins, the repeat is dropped */
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":[%s]}",
             ADDON("a", REL("1.0.0", "stable", "6.0.0", "false", NO_PERMS, "")
                        "," REL("1.0.0", "alfa", "6.0.0", "true", NO_PERMS, "")));
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(1, g_list.n_rel);
    TEST_ASSERT_EQUAL(1, g_list.dropped);
    TEST_ASSERT_EQUAL(ADU_CH_STABLE, g_list.rel[0].channel);
    TEST_ASSERT_FALSE(g_list.rel[0].yanked);
}

void test_list_text_fields(void)
{
    static char doc[8192];
    char long_text[200];

    memset(long_text, 'a', sizeof(long_text));
    long_text[150] = '\0';
    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\",\"addons\":["
             "{\"id\":\"noname\"},"
             "{\"id\":\"emptyname\",\"name\":\"\"},"
             "{\"id\":\"long\",\"name\":\"%s\",\"summary\":\"%s\","
             "\"homepage\":\"http://x.example/\"},"
             "{\"id\":\"ctl\",\"name\":\"two\\nlines\\ttab\",\"summary\":\"a\\u0001b\","
             "\"homepage\":\"https://x.example/a b\"},"
             "{\"id\":\"utf\",\"summary\":\"%.*s\xc3\xa9\xc3\xa9\"},"
             "{\"id\":\"ok\",\"homepage\":\"https://x.example/ok\"}]}",
             long_text, long_text, 98, long_text);
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
    TEST_ASSERT_EQUAL(6, g_list.n_addons);
    TEST_ASSERT_EQUAL_STRING("noname", adu_list_find(&g_list, "noname")->name);
    TEST_ASSERT_EQUAL_STRING("emptyname", adu_list_find(&g_list, "emptyname")->name);
    TEST_ASSERT_EQUAL_STRING("", adu_list_find(&g_list, "noname")->summary);
    TEST_ASSERT_EQUAL_STRING("", adu_list_find(&g_list, "noname")->homepage);

    const adu_addon_t *l = adu_list_find(&g_list, "long");

    TEST_ASSERT_EQUAL(ADU_NAME_LEN - 1, strlen(l->name));
    TEST_ASSERT_EQUAL(ADU_SUMMARY_LEN - 1, strlen(l->summary));
    TEST_ASSERT_EQUAL_STRING("", l->homepage);                   /* plain http: none */

    const adu_addon_t *c = adu_list_find(&g_list, "ctl");

    TEST_ASSERT_EQUAL_STRING("two lines tab", c->name);          /* controls become spaces */
    TEST_ASSERT_EQUAL_STRING("a b", c->summary);
    TEST_ASSERT_EQUAL_STRING("", c->homepage);                   /* a space in it */

    /* a cut falls between characters: 98 + a two-byte character is 100 bytes,
       one too many for the 99 that fit; the character goes whole */
    const adu_addon_t *u = adu_list_find(&g_list, "utf");

    TEST_ASSERT_EQUAL(98, strlen(u->summary));
    TEST_ASSERT_EQUAL_STRING("https://x.example/ok", adu_list_find(&g_list, "ok")->homepage);
}

void test_list_sorted_newest_first(void)
{
    static const char DOC[] = LIST("wican_pro", ADDON("a",
        REL("0.1.1", "stable", "6.0.0", "false", NO_PERMS, "") ","
        REL("0.1.5", "stable", "6.0.0", "false", NO_PERMS, "") ","
        REL("0.1.3-beta.2", "beta", "6.0.0", "false", NO_PERMS, "") ","
        REL("0.1.3", "stable", "6.0.0", "false", NO_PERMS, "") ","
        REL("0.1.10", "stable", "6.0.0", "false", NO_PERMS, "") ","
        REL("0.1.3-beta.10", "beta", "6.0.0", "false", NO_PERMS, "")));
    static const char *const ORDER[] =
    {
        "0.1.10", "0.1.5", "0.1.3", "0.1.3-beta.10", "0.1.3-beta.2", "0.1.1",
    };

    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(DOC));

    const adu_addon_t *a = adu_list_find(&g_list, "a");

    TEST_ASSERT_EQUAL(6, a->n);

    for (size_t i = 0; i < 6; i++)
    {
        TEST_ASSERT_EQUAL_STRING(ORDER[i], adu_list_release(&g_list, a, i)->version);
    }
}
