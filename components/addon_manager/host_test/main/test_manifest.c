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
 * @file test_manifest.c
 * @brief manifest.json: what is taken, what is refused and with which
 *        sentence, and the scanner's edges.
 */
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"

static addon_manifest_t m;
static char err[80];

static esp_err_t parse(const char *json)
{
    return addon_manifest_parse(json, strlen(json), &m, err, sizeof(err));
}

void test_manifest_full(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse(
        "{ \"id\": \"hello\", \"version\": \"1.2.0\", \"name\": \"Hello\",\n"
        "  \"main\": \"start.be\", \"firmware\": \">=6.1.0\",\n"
        "  \"permissions\": [\"serial\", \"events\"],\n"
        "  \"resources\": {\"psram_kb\": 256, \"internal_kb\": 0,"
        " \"cpu\": \"normal\"} }"));
    TEST_ASSERT_EQUAL_STRING("hello", m.id);
    TEST_ASSERT_EQUAL_STRING("1.2.0", m.version);
    TEST_ASSERT_EQUAL_STRING("Hello", m.name);
    TEST_ASSERT_EQUAL_STRING("start.be", m.main);
    TEST_ASSERT_EQUAL_STRING(">=6.1.0", m.firmware);
    TEST_ASSERT_EQUAL(2, m.n_permissions);
    TEST_ASSERT_EQUAL(256, m.psram_kb);
    TEST_ASSERT_EQUAL(ADDON_CPU_NORMAL, m.cpu);
    TEST_ASSERT_EQUAL_STRING("", err);
}

void test_manifest_defaults(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse("{\"id\":\"a\",\"version\":\"1\"}"));
    TEST_ASSERT_EQUAL_STRING("main.be", m.main);
    TEST_ASSERT_EQUAL(ADDON_PSRAM_KB_DEFAULT, m.psram_kb);
    TEST_ASSERT_EQUAL(ADDON_CPU_LOW, m.cpu);
    TEST_ASSERT_EQUAL_STRING("", m.name);
    TEST_ASSERT_EQUAL(0, m.n_permissions);
    TEST_ASSERT_EQUAL(ESP_OK, parse("{\"id\":\"a\",\"version\":\"1\","
                                    "\"resources\":{},\"permissions\":[]}"));
}

void test_manifest_unknown_keys_skipped(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse(
        "{\"x\":{\"a\":[1,2,{\"b\":null}],\"c\":\"}\"},\"id\":\"a_1\","
        "\"a_very_long_key_name_skipped\":true,\"version\":\"0.1\","
        "\"resources\":{\"later\":[false],\"psram_kb\":16},\"n\":-1.5e3}"));
    TEST_ASSERT_EQUAL_STRING("a_1", m.id);
    TEST_ASSERT_EQUAL(16, m.psram_kb);
}

void test_manifest_escapes(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse(
        "{\"id\":\"a\",\"version\":\"1\",\"name\":\"say \\\"hi\\\"\\u0041\\u00e9\"}"));
    TEST_ASSERT_EQUAL_STRING("say \"hi\"A?", m.name);
}

static void refused(const char *json, const char *sentence)
{
    TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, parse(json), json);
    TEST_ASSERT_EQUAL_STRING_MESSAGE(sentence, err, json);
}

void test_manifest_refusals(void)
{
    refused("{\"version\":\"1\"}", "the id is missing");
    refused("{\"id\":\"Hello\",\"version\":\"1\"}",
            "the id must be 1 to 15 of a-z, 0-9 and _");
    refused("{\"id\":\"a-b\",\"version\":\"1\"}",
            "the id must be 1 to 15 of a-z, 0-9 and _");
    refused("{\"id\":\"abcdefghijklmnop\",\"version\":\"1\"}",
            "the id must be 1 to 15 of a-z, 0-9 and _");
    refused("{\"id\":7,\"version\":\"1\"}",
            "the id must be 1 to 15 of a-z, 0-9 and _");
    refused("{\"id\":\"a\"}", "the version is missing");
    refused("{\"id\":\"a\",\"version\":\"1\",\"main\":\"../x.be\"}",
            "main must be a file name ending in .be");
    refused("{\"id\":\"a\",\"version\":\"1\",\"main\":\"x.py\"}",
            "main must be a file name ending in .be");
    refused("{\"id\":\"a\",\"version\":\"1\",\"main\":\"d/x.be\"}",
            "main must be a file name ending in .be");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"psram_kb\":8}}",
            "psram_kb must be a whole number from 16 to 1024");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"psram_kb\":2048}}",
            "psram_kb must be a whole number from 16 to 1024");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"psram_kb\":64.5}}",
            "psram_kb must be a whole number from 16 to 1024");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"psram_kb\":1e999}}",
            "psram_kb must be a whole number from 16 to 1024");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"internal_kb\":1}}",
            "internal_kb must be 0: an add-on gets no internal RAM");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":"
            "{\"cpu\":\"high\"}}", "cpu must be \"low\" or \"normal\"");
    refused("{\"id\":\"a\",\"version\":\"1\",\"resources\":[]}",
            "resources must be an object");
    refused("{\"id\":\"a\",\"version\":\"1\",\"permissions\":\"all\"}",
            "permissions must be a list of names");
    refused("{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"\"]}",
            "permissions must be a list of names");
    refused("{\"id\":\"a\",\"version\":\"1234567890123456\"}",
            "the version must be a text of 1 to 15 characters");
}

void test_manifest_malformed(void)
{
    refused("[1]", "manifest.json is not a JSON object");
    refused("", "manifest.json is not a JSON object");
    refused("{\"id\":\"a\",\"version\":\"1\"", "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",}", "manifest.json is not valid JSON");
    refused("{\"id\":\"a\" \"version\":\"1\"}", "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",\"x\":[1,],\"version\":\"1\"}",
            "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",\"x\":tru,\"version\":\"1\"}",
            "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",\"x\":\"bad \\q\",\"version\":\"1\"}",
            "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",\"x\":\"line\nbreak\",\"version\":\"1\"}",
            "manifest.json is not valid JSON");
    refused("{\"id\":\"a\",\"version\":\"1\"} {}",
            "manifest.json has text after its object");

    /* not NUL-terminated: the length is what counts */
    const char *two = "{\"id\":\"a\",\"version\":\"1\"}{\"id\":\"b\"}";

    TEST_ASSERT_EQUAL(ESP_OK, addon_manifest_parse(two, 24, &m, err,
                                                   sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("a", m.id);
}

void test_manifest_limits(void)
{
    static char big[ADDON_MANIFEST_MAX + 2];
    char deep[64] = "{\"id\":\"a\",\"version\":\"1\",\"x\":";
    size_t n = strlen(deep);

    memset(big, ' ', sizeof(big) - 1);
    big[0] = '{';
    big[sizeof(big) - 2] = '}';
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE,
                      addon_manifest_parse(big, sizeof(big) - 1, &m, err,
                                           sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("manifest.json is larger than 4 KB", err);

    for (int i = 0; i < 9; i++)
    {
        deep[n++] = '[';
    }

    for (int i = 0; i < 9; i++)
    {
        deep[n++] = ']';
    }

    deep[n++] = '}';
    deep[n] = '\0';
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, parse(deep));
    TEST_ASSERT_EQUAL_STRING("manifest.json is nested too deep", err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manifest_parse(NULL, 0, &m, err, sizeof(err)));
}

void test_names(void)
{
    TEST_ASSERT_TRUE(addon_id_ok("a"));
    TEST_ASSERT_TRUE(addon_id_ok("mesh_link_2"));
    TEST_ASSERT_TRUE(addon_id_ok("abcdefghijklmno"));
    TEST_ASSERT_FALSE(addon_id_ok("abcdefghijklmnop"));
    TEST_ASSERT_FALSE(addon_id_ok(""));
    TEST_ASSERT_FALSE(addon_id_ok(NULL));
    TEST_ASSERT_FALSE(addon_id_ok("a.b"));
    TEST_ASSERT_FALSE(addon_id_ok("A"));

    TEST_ASSERT_TRUE(addon_file_name_ok("main.be"));
    TEST_ASSERT_TRUE(addon_file_name_ok("Mesh-2.v1.be"));
    TEST_ASSERT_FALSE(addon_file_name_ok(".be"));
    TEST_ASSERT_FALSE(addon_file_name_ok(".hidden.be"));
    TEST_ASSERT_FALSE(addon_file_name_ok("a..be"));
    TEST_ASSERT_FALSE(addon_file_name_ok("a/b.be"));
    TEST_ASSERT_FALSE(addon_file_name_ok("a\\b.be"));
    TEST_ASSERT_FALSE(addon_file_name_ok("main.bec"));
    TEST_ASSERT_FALSE(addon_file_name_ok("abcdefghijklmnopqrstuvwxyzabc.be"));

    TEST_ASSERT_TRUE(addon_event_name_ok("tick"));
    TEST_ASSERT_TRUE(addon_event_name_ok("rx.text"));
    TEST_ASSERT_FALSE(addon_event_name_ok("Tick"));
    TEST_ASSERT_FALSE(addon_event_name_ok("0123456789abcdef"));

    TEST_ASSERT_EQUAL_STRING("running", addon_state_name(ADDON_STATE_RUNNING));
    TEST_ASSERT_EQUAL_STRING("disabled",
                             addon_state_name(ADDON_STATE_DISABLED));
    TEST_ASSERT_EQUAL_STRING("?", addon_state_name((addon_state_t)99));
    TEST_ASSERT_EQUAL_STRING("", addon_reason_name(ADDON_REASON_NONE));
    TEST_ASSERT_EQUAL_STRING("timeout",
                             addon_reason_name(ADDON_REASON_TIMEOUT));
    TEST_ASSERT_EQUAL_STRING("sleep", addon_reason_name(ADDON_REASON_SLEEP));
    TEST_ASSERT_EQUAL_STRING("?", addon_reason_name((addon_reason_t)99));
    TEST_ASSERT_EQUAL_STRING("normal", addon_cpu_class_name(ADDON_CPU_NORMAL));
}
