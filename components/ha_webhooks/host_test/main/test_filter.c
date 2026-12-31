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
 * @file test_filter.c
 * @brief What a reduced push keeps (2026-12-24, pure): the identity, sleep and
 *        battery keys always, the listed values only, an empty autopid_data
 *        dropped, `gps` gated by its entry, the config tables only when
 *        due and cut to the listed parameters, the markers in the body, a
 *        resync left pending, and the sleep entry's push never reduced.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "ha_webhooks_private.h"

static cJSON *parse(const char *json)
{
    cJSON *o = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL_MESSAGE(o, json);
    return o;
}

static bool has(const cJSON *o, const char *section, const char *key)
{
    const cJSON *s = cJSON_GetObjectItemCaseSensitive(o, section);

    if (key == NULL)
    {
        return s != NULL;
    }

    return s != NULL && cJSON_GetObjectItemCaseSensitive(s, key) != NULL;
}

#define BODY \
    "{\"schema\":1,\"snapshot\":true," \
    "\"status\":{\"device_id\":\"d\",\"fw_version\":\"1\",\"hw_version\":\"2\"," \
    "\"sleep_state\":\"awake\",\"short_wake\":false,\"webhook_rev\":\"r\"," \
    "\"sleep_cause\":\"none\",\"sleep_in_s\":0,\"keep_awake_s\":0," \
    "\"wake_after_s\":0,\"battery_low\":true,\"battery_low_last_v\":11.5," \
    "\"battery_low_last_time\":1,\"battery_protect\":false," \
    "\"battery_protect_v\":0,\"battery_protect_time\":0," \
    "\"sta_ip\":\"1.2.3.4\",\"batt_voltage\":12.6}," \
    "\"autopid_data\":{\"SOC\":80,\"Speed\":0,\"Odometer\":5}}"

static const char *const CFG =
    "{\"pids\":[{\"name\":\"p1\",\"parameters\":[{\"name\":\"SOC\"},"
    "{\"name\":\"Odometer\"}]},{\"name\":\"p2\",\"parameters\":"
    "[{\"name\":\"Temp\"}]}],\"filters\":[{\"parameters\":"
    "[{\"name\":\"Speed\"}]}],\"other\":1}";

void test_filter_keeps_identity_and_battery(void)
{
    cJSON *root = parse(BODY);

    hw_reduced_finish(root, "SOC", NULL, NULL, 120);

    /* the listed value, and the keys the receiver and ha_webhooks_pushed()
       callers rely on */
    TEST_ASSERT_TRUE(has(root, "autopid_data", "SOC"));
    TEST_ASSERT_FALSE(has(root, "autopid_data", "Speed"));
    TEST_ASSERT_FALSE(has(root, "autopid_data", "Odometer"));
    static const char *const KEPT[] =
    { "device_id", "fw_version", "hw_version", "sleep_state", "short_wake",
      "webhook_rev", "sleep_cause", "sleep_in_s", "keep_awake_s",
      "wake_after_s", "battery_low", "battery_low_last_v",
      "battery_low_last_time", "battery_protect", "battery_protect_v",
      "battery_protect_time" };

    for (size_t i = 0; i < sizeof(KEPT) / sizeof(KEPT[0]); i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(has(root, "status", KEPT[i]), KEPT[i]);
    }

    TEST_ASSERT_FALSE(has(root, "status", "sta_ip"));
    TEST_ASSERT_FALSE(has(root, "status", "batt_voltage"));
    cJSON_Delete(root);

    /* a status key can be listed too */
    root = parse(BODY);
    hw_reduced_finish(root, "batt_voltage", NULL, NULL, 120);
    TEST_ASSERT_TRUE(has(root, "status", "batt_voltage"));
    TEST_ASSERT_FALSE(has(root, "status", "sta_ip"));
    cJSON_Delete(root);
}

void test_filter_drops_an_empty_autopid_data(void)
{
    cJSON *root = parse(BODY);

    hw_reduced_finish(root, "Nothing", NULL, NULL, 120);
    TEST_ASSERT_FALSE(has(root, "autopid_data", NULL));
    TEST_ASSERT_TRUE(has(root, "status", "device_id")); /* never dropped */
    cJSON_Delete(root);

    /* no list at all: the status minimum only */
    root = parse(BODY);
    hw_reduced_finish(root, "", NULL, NULL, 120);
    TEST_ASSERT_FALSE(has(root, "autopid_data", NULL));
    TEST_ASSERT_TRUE(has(root, "status", "battery_low"));
    cJSON_Delete(root);
}

void test_filter_gps_gating(void)
{
    cJSON *root = parse(BODY);

    hw_reduced_finish(root, "SOC", NULL, parse("{\"latitude\":1}"), 120);
    TEST_ASSERT_FALSE(has(root, "gps", NULL));
    cJSON_Delete(root);

    root = parse(BODY);
    hw_reduced_finish(root, "SOC, gps", NULL, parse("{\"latitude\":1}"), 120);
    TEST_ASSERT_TRUE(has(root, "gps", "latitude"));
    cJSON_Delete(root);

    /* listed but no fix: no section */
    root = parse(BODY);
    hw_reduced_finish(root, "gps", NULL, NULL, 120);
    TEST_ASSERT_FALSE(has(root, "gps", NULL));
    cJSON_Delete(root);
}

void test_filter_config_only_when_due(void)
{
    cJSON *cfg = parse(CFG);
    cJSON *root = parse(BODY);

    hw_reduced_finish(root, "SOC,Speed", NULL, NULL, 120); /* not due */
    TEST_ASSERT_FALSE(has(root, "config", NULL));
    cJSON_Delete(root);

    root = parse(BODY);
    hw_reduced_finish(root, "SOC,Speed", cfg, NULL, 120); /* due */
    TEST_ASSERT_TRUE(has(root, "config", NULL));

    const cJSON *c = cJSON_GetObjectItemCaseSensitive(root, "config");
    const cJSON *pids = cJSON_GetObjectItemCaseSensitive(c, "pids");

    /* p1 with SOC only; p2 (Temp) is not listed; other members are not
       carried; the filter's Speed is */
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(pids));
    const cJSON *params = cJSON_GetObjectItemCaseSensitive(
        cJSON_GetArrayItem(pids, 0), "parameters");

    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(params));
    TEST_ASSERT_EQUAL_STRING("SOC", cJSON_GetObjectItemCaseSensitive(
        cJSON_GetArrayItem(params, 0), "name")->valuestring);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(
        cJSON_GetObjectItemCaseSensitive(c, "filters")));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(c, "other"));
    cJSON_Delete(root);

    /* nothing listed is in the tables: no config section */
    root = parse(BODY);
    hw_reduced_finish(root, "Unknown", cfg, NULL, 120);
    TEST_ASSERT_FALSE(has(root, "config", NULL));
    cJSON_Delete(root);
    cJSON_Delete(cfg);
}

void test_filter_markers_in_the_body(void)
{
    cJSON *root = parse(BODY);

    hw_reduced_finish(root, "SOC", NULL, NULL, 300);
    TEST_ASSERT_TRUE(cJSON_IsTrue(
        cJSON_GetObjectItemCaseSensitive(root, "partial")));
    TEST_ASSERT_TRUE(cJSON_IsFalse(
        cJSON_GetObjectItemCaseSensitive(root, "snapshot")));
    TEST_ASSERT_EQUAL_INT(300, cJSON_GetObjectItemCaseSensitive(
        root, "next_s")->valueint);
    cJSON_Delete(root);

    /* a full push: snapshot as built, no partial, no next_s */
    root = parse(BODY);
    hw_apply_markers(root, false, true, 300);
    TEST_ASSERT_TRUE(cJSON_IsTrue(
        cJSON_GetObjectItemCaseSensitive(root, "snapshot")));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(root, "partial"));
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(root, "next_s"));
    cJSON_Delete(root);

    root = parse(BODY);
    hw_apply_markers(root, false, false, 300);
    TEST_ASSERT_TRUE(cJSON_IsFalse(
        cJSON_GetObjectItemCaseSensitive(root, "snapshot")));
    cJSON_Delete(root);
}

void test_filter_resync_stays_pending_and_flush_is_whole(void)
{
    /* a reduced build leaves a pending resync; a full build takes it */
    TEST_ASSERT_FALSE(hw_resync_taken(true, true));
    TEST_ASSERT_TRUE(hw_resync_taken(true, false));
    TEST_ASSERT_FALSE(hw_resync_taken(false, false));
    TEST_ASSERT_FALSE(hw_resync_taken(false, true));

    /* the sleep entry's push is never reduced */
    TEST_ASSERT_TRUE(hw_reduced_applies(true, false));
    TEST_ASSERT_FALSE(hw_reduced_applies(true, true));
    TEST_ASSERT_FALSE(hw_reduced_applies(false, false));
    TEST_ASSERT_FALSE(hw_reduced_applies(false, true));
}

/* an allocator that fails from the n-th call on */
static int s_allocs_left;

static void *failing_malloc(size_t n)
{
    if (s_allocs_left <= 0)
    {
        return NULL;
    }

    s_allocs_left--;
    return malloc(n);
}

/* out of memory while cutting the tables: whenever the cut says it is
   whole it equals the cut made with memory to spare, else it says so */
void test_filter_config_short_cut_is_reported(void)
{
    cJSON *cfg = parse(CFG);
    bool whole = false;
    cJSON *ref = hw_config_filtered(cfg, "SOC,Speed", &whole);

    TEST_ASSERT_TRUE(whole);
    char *want = cJSON_PrintUnformatted(ref);
    int shorts = 0;

    for (int n = 0; n < 60; n++)
    {
        cJSON_Hooks fail = { failing_malloc, free };
        cJSON_Hooks normal = { malloc, free };

        s_allocs_left = n;
        cJSON_InitHooks(&fail);
        cJSON *got = hw_config_filtered(cfg, "SOC,Speed", &whole);
        cJSON_InitHooks(&normal);

        if (whole)
        {
            char *text = cJSON_PrintUnformatted(got);

            TEST_ASSERT_EQUAL_STRING(want, text);
            free(text);
        }
        else
        {
            shorts++;
        }

        cJSON_Delete(got);
    }

    TEST_ASSERT_TRUE(shorts > 0); /* the failures were reached */

    cJSON *root = parse(BODY); /* no tables due: nothing to cut short */

    TEST_ASSERT_TRUE(hw_reduced_finish(root, "SOC", NULL, NULL, 120));
    cJSON_Delete(root);
    free(want);
    cJSON_Delete(ref);
    cJSON_Delete(cfg);
}

/* ---- the add-on update keys (2026-12-30) ---------------------------------- */

static bool s_prov_ok;
static bool s_prov_avail;
static int s_prov_count;
static const char *s_prov_names = "";
static size_t s_prov_cap;

static bool prov(bool *available, int *count, char *names, size_t cap)
{
    s_prov_cap = cap;

    if (!s_prov_ok)
    {
        return false;
    }

    *available = s_prov_avail;
    *count = s_prov_count;
    snprintf(names, cap, "%s", s_prov_names);
    return true;
}

void test_filter_addon_keys_from_the_provider(void)
{
    cJSON *st = cJSON_CreateObject();

    s_prov_ok = true;
    s_prov_avail = true;
    s_prov_count = 2;
    s_prov_names = "meshtastic 0.1.5, ridgid 0.1.1";
    hw_status_addon_keys(st, prov);
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(st, "addon_update_available")));
    TEST_ASSERT_EQUAL_INT(2, cJSON_GetObjectItem(st, "addon_updates")->valueint);
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5, ridgid 0.1.1",
                             cJSON_GetObjectItem(st, "addon_updates_list")->valuestring);
    TEST_ASSERT_EQUAL_UINT(HA_WEBHOOKS_ADDON_NAMES_LEN, s_prov_cap);
    TEST_ASSERT_EQUAL_UINT(97, s_prov_cap); /* 96 characters and the NUL */
    cJSON_Delete(st);

    /* nothing to install: the keys are there, false / 0 / "" */
    st = cJSON_CreateObject();
    s_prov_avail = false;
    s_prov_count = 0;
    s_prov_names = "";
    hw_status_addon_keys(st, prov);
    TEST_ASSERT_TRUE(cJSON_IsFalse(cJSON_GetObjectItem(st, "addon_update_available")));
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetObjectItem(st, "addon_updates")->valueint);
    TEST_ASSERT_EQUAL_STRING("", cJSON_GetObjectItem(st, "addon_updates_list")->valuestring);
    cJSON_Delete(st);
}

void test_filter_addon_keys_absent_without_a_word(void)
{
    cJSON *st = cJSON_CreateObject();

    hw_status_addon_keys(st, NULL);     /* no provider wired */
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(st));
    s_prov_ok = false;                  /* a provider with nothing to say */
    hw_status_addon_keys(st, prov);
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(st));
    hw_status_addon_keys(NULL, prov);   /* no object: no crash */
    cJSON_Delete(st);
}

void test_filter_addon_available_is_always_sent(void)
{
    TEST_ASSERT_TRUE(hw_always_key("addon_update_available"));
    TEST_ASSERT_FALSE(hw_always_key("addon_updates"));
    TEST_ASSERT_FALSE(hw_always_key("addon_updates_list"));

    /* a reduced push keeps the flag, and drops the count unless listed */
    cJSON *root = parse("{\"status\":{\"device_id\":\"d\","
                        "\"addon_update_available\":true,\"addon_updates\":1,"
                        "\"addon_updates_list\":\"a 1.0.0\"},\"autopid_data\":{}}");

    hw_reduced_finish(root, "", NULL, NULL, 120);
    TEST_ASSERT_TRUE(has(root, "status", "addon_update_available"));
    TEST_ASSERT_FALSE(has(root, "status", "addon_updates"));
    TEST_ASSERT_FALSE(has(root, "status", "addon_updates_list"));
    cJSON_Delete(root);

    root = parse("{\"status\":{\"device_id\":\"d\",\"addon_updates\":1},"
                 "\"autopid_data\":{}}");
    hw_reduced_finish(root, "addon_updates", NULL, NULL, 120);
    TEST_ASSERT_TRUE(has(root, "status", "addon_updates"));
    cJSON_Delete(root);
}

/* the add-on update keys (2026-12-30), run from test_main.c */
void run_addon_key_tests(void)
{
    RUN_TEST(test_filter_addon_keys_from_the_provider);
    RUN_TEST(test_filter_addon_keys_absent_without_a_word);
    RUN_TEST(test_filter_addon_available_is_always_sent);
}
