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
 * @file test_hooks_manifest.c
 * @brief The manifest's hook keys: statuses, events, actions, values and
 *        settings, what is taken and every refusal with its sentence.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"

static addon_manifest_t m;
static char err[ADDON_DETAIL_LEN];  /* the slot's detail: a sentence fits */
static char doc[2048];

/** A manifest of add-on "demo" with @p extra keys. */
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

void test_hooks_manifest_full(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(
        "\"statuses\":[{\"id\":\"demo_ready\",\"label\":\"Demo ready\"},"
        "{\"id\":\"demo\"}],"
        "\"events\":[\"tick\",\"button\"],"
        "\"actions\":[{\"name\":\"ping\",\"label\":\"Ping the demo\"}],"
        "\"values\":[{\"name\":\"count\",\"unit\":\"\"},{\"name\":\"temp\","
        "\"unit\":\"C\",\"later\":{\"x\":[1]}}],"
        "\"settings\":[{\"key\":\"interval_s\",\"type\":\"int\",\"default\":10,"
        "\"min\":1,\"max\":3600,\"label\":\"Interval\"},"
        "{\"default\":true,\"key\":\"loud\",\"type\":\"bool\"},"
        "{\"key\":\"greeting\",\"type\":\"string\",\"default\":\"hi\"},"
        "{\"key\":\"n\",\"type\":\"int\"}]"));

    const addon_hooks_t *h = &m.hooks;

    TEST_ASSERT_EQUAL(2, h->n_status);
    TEST_ASSERT_EQUAL_STRING("demo_ready", h->status[0].id);
    TEST_ASSERT_EQUAL_STRING("Demo ready", h->status[0].label);
    TEST_ASSERT_EQUAL_STRING("demo", h->status[1].label); /* the id */
    TEST_ASSERT_EQUAL(2, h->n_events);
    TEST_ASSERT_EQUAL_STRING("button", h->event[1]);
    TEST_ASSERT_EQUAL(1, h->n_actions);
    TEST_ASSERT_EQUAL_STRING("ping", h->action[0].name);
    TEST_ASSERT_EQUAL_STRING("Ping the demo", h->action[0].label);
    TEST_ASSERT_EQUAL(2, h->n_values);
    TEST_ASSERT_EQUAL_STRING("C", h->value[1].unit);
    TEST_ASSERT_EQUAL(4, h->n_settings);
    TEST_ASSERT_EQUAL(ADDON_SET_INT, h->setting[0].type);
    TEST_ASSERT_EQUAL(10, h->setting[0].def_int);
    TEST_ASSERT_EQUAL(1, h->setting[0].min);
    TEST_ASSERT_EQUAL(3600, h->setting[0].max);
    TEST_ASSERT_EQUAL_STRING("Interval", h->setting[0].label);
    TEST_ASSERT_EQUAL(ADDON_SET_BOOL, h->setting[1].type);
    TEST_ASSERT_TRUE(h->setting[1].def_bool);
    TEST_ASSERT_EQUAL_STRING("loud", h->setting[1].label);
    TEST_ASSERT_EQUAL(ADDON_SET_STRING, h->setting[2].type);
    TEST_ASSERT_EQUAL_STRING("hi", h->setting[2].def_str);
    TEST_ASSERT_EQUAL(0, h->setting[3].def_int);         /* no default */
    TEST_ASSERT_EQUAL(INT32_MIN, h->setting[3].min);
    TEST_ASSERT_EQUAL(INT32_MAX, h->setting[3].max);
}

void test_hooks_manifest_none_and_empty(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with("\"x\":0"));
    TEST_ASSERT_EQUAL(0, m.hooks.n_status + m.hooks.n_events +
                      m.hooks.n_actions + m.hooks.n_values +
                      m.hooks.n_settings);
    TEST_ASSERT_EQUAL(ESP_OK, parse_with("\"statuses\":[],\"events\":[],"
                                         "\"actions\":[],\"values\":[],"
                                         "\"settings\":[]"));
    /* a default left out of an int with a min above 0 is its min */
    TEST_ASSERT_EQUAL(ESP_OK, parse_with("\"settings\":[{\"key\":\"a\","
                                         "\"type\":\"int\",\"min\":5}]"));
    TEST_ASSERT_EQUAL(5, m.hooks.setting[0].def_int);
}

void test_hooks_manifest_limits(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, parse_with(
        "\"statuses\":[{\"id\":\"demo\"},{\"id\":\"demo_a\"},{\"id\":\"demo_b\"},"
        "{\"id\":\"demo_c\"}],"
        "\"events\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\"]"));
    refused("\"statuses\":[{\"id\":\"demo\"},{\"id\":\"demo_a\"},"
            "{\"id\":\"demo_b\"},{\"id\":\"demo_c\"},{\"id\":\"demo_d\"}]",
            "statuses: 4 at most");
    refused("\"events\":[\"a\",\"b\",\"c\",\"d\",\"e\",\"f\",\"g\",\"h\",\"i\"]",
            "events: 8 at most");
    refused("\"actions\":[{\"name\":\"a\"},{\"name\":\"b\"},{\"name\":\"c\"},"
            "{\"name\":\"d\"},{\"name\":\"e\"}]", "actions: 4 at most");

    char extra[1024];
    size_t n = (size_t)snprintf(extra, sizeof(extra), "\"values\":[");

    for (int i = 0; i < 17; i++)
    {
        n += (size_t)snprintf(extra + n, sizeof(extra) - n, "%s{\"name\":"
                              "\"v%d\"}", i ? "," : "", i);
    }

    snprintf(extra + n, sizeof(extra) - n, "]");
    refused(extra, "values: 16 at most");

    n = (size_t)snprintf(extra, sizeof(extra), "\"settings\":[");

    for (int i = 0; i < 13; i++)
    {
        n += (size_t)snprintf(extra + n, sizeof(extra) - n, "%s{\"key\":"
                              "\"s%d\",\"type\":\"bool\"}", i ? "," : "", i);
    }

    snprintf(extra + n, sizeof(extra) - n, "]");
    refused(extra, "settings: 12 at most");
}

void test_hooks_manifest_refusals(void)
{
    refused("\"statuses\":{}", "statuses must be a list of {id, label}");
    refused("\"statuses\":[\"demo\"]", "statuses must be a list of {id, label}");
    refused("\"statuses\":[{\"label\":\"x\"}]", "a status needs an id");
    refused("\"statuses\":[{\"id\":\"demo_abcdefghijkl\"}]",
            "a status id must be 1 to 15 of a-z, 0-9 and _");
    refused("\"statuses\":[{\"id\":\"other\"}]",
            "status other must be named demo or demo_...");
    refused("\"statuses\":[{\"id\":\"demox\"}]",
            "status demox must be named demo or demo_...");
    refused("\"statuses\":[{\"id\":\"demo_\"}]",
            "status demo_ must be named demo or demo_...");
    refused("\"statuses\":[{\"id\":\"demo_A\"}]",
            "status demo_A must be named demo or demo_...");
    refused("\"statuses\":[{\"id\":\"demo\",\"label\":"
            "\"a label that is longer than 31 chars\"}]",
            "a status label must be a text of 31 characters at most");
    refused("\"statuses\":[{\"id\":\"demo\"},{\"id\":\"demo\"}]",
            "statuses: demo is given twice");

    refused("\"events\":\"tick\"", "events must be a list of names");
    refused("\"events\":[\"Tick\"]",
            "an event name must be 1 to 15 of a-z, 0-9 and _");
    refused("\"events\":[\"a.b\"]",
            "an event name must be 1 to 15 of a-z, 0-9 and _");
    refused("\"events\":[\"\"]",
            "an event name must be 1 to 15 of a-z, 0-9 and _");
    refused("\"events\":[\"tick\",\"tick\"]", "events: tick is given twice");

    refused("\"actions\":[1]", "actions must be a list of {name, label}");
    refused("\"actions\":[{\"label\":\"x\"}]", "an action needs a name");
    refused("\"actions\":[{\"name\":\"a.b\"}]",
            "an action name must be 1 to 15 of a-z, 0-9 and _");
    refused("\"actions\":[{\"name\":\"a\",\"label\":"
            "\"a label that is longer than 31 chars\"}]",
            "an action label must be a text of 31 characters at most");
    refused("\"actions\":[{\"name\":\"a\"},{\"name\":\"a\"}]",
            "actions: a is given twice");

    refused("\"values\":[{}]", "a value needs a name");
    refused("\"values\":[{\"name\":\"Count\"}]",
            "a value name must be 1 to 15 of a-z, 0-9 and _");
    refused("\"values\":[{\"name\":\"a\",\"unit\":\"furlongs\"}]",
            "a value unit must be a text of 7 characters at most");
    refused("\"values\":[{\"name\":\"a\"},{\"name\":\"a\"}]",
            "values: a is given twice");
}

void test_hooks_manifest_setting_refusals(void)
{
    refused("\"settings\":[[]]",
            "settings must be a list of {key, type, default, ...}");
    refused("\"settings\":[{\"type\":\"int\"}]", "a setting needs a key");
    refused("\"settings\":[{\"key\":\"A\",\"type\":\"int\"}]",
            "a setting key must be 1 to 15 of a-z, 0-9 and _");
    refused("\"settings\":[{\"key\":\"a\"}]",
            "setting a needs a type (int, bool or string)");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"float\"}]",
            "setting a: its type must be int, bool or string");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"integer_number\"}]",
            "setting a: its type must be int, bool or string");
    refused("\"settings\":[{\"key\":\"a\",\"type\":7}]",
            "a setting's type must be int, bool or string");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"real\"}]",
            "setting a: real is not supported yet (int, bool, string)");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"default\":1.5}]",
            "setting a: its default must be a whole number");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"default\":\"1\"}]",
            "setting a: its default must be a whole number");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"min\":0.5}]",
            "setting a: its min and max must be whole numbers");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"max\":\"9\"}]",
            "setting a: its min and max must be whole numbers");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\","
            "\"max\":3000000000}]",
            "setting a: its min and max must be whole numbers");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"min\":5,"
            "\"max\":1}]", "setting a: its min is above its max");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"int\",\"min\":1,"
            "\"max\":5,\"default\":9}]",
            "setting a: its default is outside its min and max");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\",\"default\":1}]",
            "setting a: its default must be true or false");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\",\"min\":1}]",
            "setting a: min and max are for numbers");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"string\",\"default\":5}]",
            "setting a: its default must be a text, 63 chars at most");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"string\",\"default\":"
            "\"0123456789012345678901234567890123456789012345678901234567890123"
            "\"}]", "setting a: its default must be a text, 63 chars at most");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\",\"default\":null}]",
            "a setting's default must be a number, true or false, or a text");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\",\"label\":"
            "\"a label that is longer than 31 chars\"}]",
            "a setting label must be a text of 31 characters at most");
    refused("\"settings\":[{\"key\":\"a\",\"type\":\"bool\"},{\"key\":\"a\","
            "\"type\":\"int\"}]", "settings: a is given twice");
}
