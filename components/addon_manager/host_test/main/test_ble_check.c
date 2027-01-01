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
 * @file test_ble_check.c
 * @brief The `ble` block of the manifest and the combination check of the
 *        add-ons' Bluetooth needs (2026-12-28): every row, a clean
 *        combination, the manifest refusals with their sentences, and the
 *        `ble_check` JSON of GET /api/addons.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble.h"

/* ---- the manifest block ----------------------------------------------------------- */

static addon_manifest_t m;
static char err[160];

static esp_err_t mparse(const char *ble_block, const char *perms)
{
    char json[320];

    snprintf(json, sizeof(json),
             "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[%s]%s%s}", perms,
             ble_block[0] ? ",\"ble\":" : "", ble_block);
    return addon_manifest_parse(json, strlen(json), &m, err, sizeof(err));
}

static void refused(const char *block, const char *sentence)
{
    TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, mparse(block, ""), block);
    TEST_ASSERT_EQUAL_STRING(sentence, err);
}

void test_check_manifest_default_counts_as_scan(void)
{
    /* no block: ble.scan counts as scan, ble.state or none does not */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.scan\""));
    TEST_ASSERT_FALSE(m.ble.declared);
    TEST_ASSERT_TRUE(addon_manifest_ble_scans(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.state\""));
    TEST_ASSERT_FALSE(addon_manifest_ble_scans(&m));   /* the link only */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"sd\""));
    TEST_ASSERT_FALSE(addon_manifest_ble_scans(&m));
}

void test_check_manifest_block_values(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":true}", "\"ble.scan\""));
    TEST_ASSERT_TRUE(m.ble.declared);
    TEST_ASSERT_TRUE(m.ble.scan);
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_NONE, m.ble.connect);
    TEST_ASSERT_TRUE(addon_manifest_ble_scans(&m));

    /* a block of an add-on that only listens to the link */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":false}", "\"ble.state\""));
    TEST_ASSERT_FALSE(addon_manifest_ble_scans(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{}", ""));
    TEST_ASSERT_TRUE(m.ble.declared);
    TEST_ASSERT_FALSE(addon_manifest_ble_scans(&m));

    TEST_ASSERT_EQUAL(ESP_OK, mparse(
        "{\"scan\":true,\"connect\":\"none\",\"lease_s\":20,\"every_s\":60,"
        "\"other\":[1,{\"x\":2}]}", "\"ble.scan\""));
    TEST_ASSERT_EQUAL_UINT16(20, m.ble.lease_s);
    TEST_ASSERT_EQUAL_UINT16(60, m.ble.every_s);

    /* the edges: 1 and 60, 1 and 86400, a lease as long as its period */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"lease_s\":1,\"every_s\":1}", ""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"lease_s\":60,\"every_s\":86400}", ""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"lease_s\":60,\"every_s\":60}", ""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"every_s\":5}", ""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"lease_s\":5}", ""));
}

void test_check_manifest_refusals(void)
{
    refused("[]", "ble must be an object");
    refused("true", "ble must be an object");
    refused("{\"scan\":\"yes\"}", "ble.scan must be true or false");
    refused("{\"scan\":1}", "ble.scan must be true or false");
    /* 2026-12-30: lease and long are accepted; they need the permission */
    refused("{\"connect\":\"lease\"}",
            "ble.connect is \"lease\" but the permission ble.connect is not asked for");
    refused("{\"connect\":\"long\"}",
            "ble.connect is \"long\" but the permission ble.connect is not asked for");
    refused("{\"connect\":\"sometimes\"}",
            "ble.connect must be \"none\", \"lease\" or \"long\"");
    refused("{\"connect\":3}",
            "ble.connect must be \"none\", \"lease\" or \"long\"");
    refused("{\"connect\":\"none-at-all\"}",
            "ble.connect must be \"none\", \"lease\" or \"long\"");
    refused("{\"lease_s\":0}", "ble.lease_s must be a whole number from 1 to 60");
    refused("{\"lease_s\":61}", "ble.lease_s must be a whole number from 1 to 60");
    refused("{\"lease_s\":2.5}", "ble.lease_s must be a whole number from 1 to 60");
    refused("{\"lease_s\":\"20\"}",
            "ble.lease_s must be a whole number from 1 to 60");
    refused("{\"every_s\":0}",
            "ble.every_s must be a whole number from 1 to 86400");
    refused("{\"every_s\":86401}",
            "ble.every_s must be a whole number from 1 to 86400");
    refused("{\"every_s\":-1}",
            "ble.every_s must be a whole number from 1 to 86400");
    refused("{\"lease_s\":20,\"every_s\":19}",
            "ble.every_s must not be less than ble.lease_s");
    refused("{\"every_s\":19,\"lease_s\":20}",
            "ble.every_s must not be less than ble.lease_s");
}

void test_check_manifest_block_and_permission_agree(void)
{
    const char *no = "ble.scan is false but the permission ble.scan is asked for";
    const char *yes = "ble.scan is true but the permission ble.scan is not asked for";

    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("{\"scan\":false}", "\"ble.scan\""));
    TEST_ASSERT_EQUAL_STRING(no, err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("{}", "\"ble.scan\""));
    TEST_ASSERT_EQUAL_STRING(no, err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("{\"lease_s\":5}", "\"ble.scan\""));
    TEST_ASSERT_EQUAL_STRING(no, err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("{\"scan\":true}", ""));
    TEST_ASSERT_EQUAL_STRING(yes, err);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("{\"scan\":true}", "\"ble.state\""));
    TEST_ASSERT_EQUAL_STRING(yes, err);
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":true}", "\"ble.scan\""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":false}", "\"ble.state\""));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":false}", ""));
}

/* ---- the check --------------------------------------------------------------------- */

static addon_bc_addon_t add_on[ADDON_MAX];
static addon_bc_finding_t f[ADDON_BC_MAX];

static size_t make(size_t n, size_t scanning)
{
    static const char *const ID[] = { "fridge", "battery", "meat", "temp", "a5",
                                      "a6", "a7", "a8" };

    for (size_t i = 0; i < n; i++)
    {
        snprintf(add_on[i].id, sizeof(add_on[i].id), "%s", ID[i]);
        add_on[i].scan = i < scanning;
        add_on[i].conn = ADDON_BLE_CONN_NONE;
    }

    return n;
}

static const addon_bc_env_t GOOD = { true, false, false };

void test_check_clean_combination(void)
{
    TEST_ASSERT_EQUAL(0, addon_ble_check(add_on, make(4, 4), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(0, addon_ble_check(add_on, make(0, 0), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(0, addon_ble_check(add_on, make(8, 4), &GOOD, f, ADDON_BC_MAX));

    /* nobody needs Bluetooth: the settings are no business of the add-ons */
    addon_bc_env_t bad = { false, true, true };

    TEST_ASSERT_EQUAL(0, addon_ble_check(add_on, make(3, 0), &bad, f, ADDON_BC_MAX));
}

void test_check_row_bluetooth_off(void)
{
    addon_bc_env_t env = { false, false, false };

    TEST_ASSERT_EQUAL(1, addon_ble_check(add_on, make(3, 2), &env, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL_STRING(
        "fridge and battery need Bluetooth, which is off (Bluetooth settings)",
        f[0].text);
}

void test_check_row_lean_profile(void)
{
    addon_bc_env_t env = { true, true, false };

    TEST_ASSERT_EQUAL(1, addon_ble_check(add_on, make(3, 1), &env, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL_STRING(
        "fridge needs the full Bluetooth RAM profile (Bluetooth settings), "
        "then a restart", f[0].text);
}

void test_check_row_too_many_scanners(void)
{
    /* 4 share it, the 5th does not */
    TEST_ASSERT_EQUAL(1, addon_ble_check(add_on, make(5, 5), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL_STRING(
        "5 add-ons want to scan; 4 can share it. Disable one of: "
        "fridge, battery, meat, temp or a5", f[0].text);

    /* add-ons that do not scan are not named, and not counted */
    TEST_ASSERT_EQUAL(1, addon_ble_check(add_on, make(8, 5), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING(
        "5 add-ons want to scan; 4 can share it. Disable one of: "
        "fridge, battery, meat, temp or a5", f[0].text);
}

void test_check_row_ap_exclusive(void)
{
    addon_bc_env_t env = { true, false, true };

    TEST_ASSERT_EQUAL(1, addon_ble_check(add_on, make(2, 2), &env, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_INFO, f[0].level);
    TEST_ASSERT_EQUAL_STRING(
        "fridge and battery stop hearing Bluetooth while someone is connected to "
        "the WiCAN's own Wi-Fi", f[0].text);
}

void test_check_rows_together_and_limits(void)
{
    addon_bc_env_t env = { false, true, true };

    /* block rows first, in the order of the table, then the info row */
    TEST_ASSERT_EQUAL(4, addon_ble_check(add_on, make(5, 5), &env, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_NOT_NULL(strstr(f[0].text, "which is off"));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[1].level);
    TEST_ASSERT_NOT_NULL(strstr(f[1].text, "full Bluetooth RAM profile"));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[2].level);
    TEST_ASSERT_NOT_NULL(strstr(f[2].text, "5 add-ons want to scan"));
    TEST_ASSERT_EQUAL(ADDON_BC_INFO, f[3].level);

    /* a short list takes the first ones only */
    TEST_ASSERT_EQUAL(2, addon_ble_check(add_on, make(5, 5), &env, f, 2));
    TEST_ASSERT_NOT_NULL(strstr(f[1].text, "full Bluetooth RAM profile"));
    TEST_ASSERT_EQUAL(0, addon_ble_check(add_on, make(5, 5), &env, f, 0));
}

void test_check_worst_case_text_whole(void)
{
    addon_bc_env_t env = { false, true, true };

    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        snprintf(add_on[i].id, sizeof(add_on[i].id), "abcdefghijklmn%c",
                 (char)('0' + i));
        add_on[i].scan = true;
    }

    size_t n = addon_ble_check(add_on, ADDON_MAX, &env, f, ADDON_BC_MAX);

    TEST_ASSERT_EQUAL(4, n);

    for (size_t i = 0; i < n; i++)
    {
        TEST_ASSERT_TRUE(strlen(f[i].text) < ADDON_BC_TEXT - 1);
    }

    /* the cap row ends with the last name, whole */
    TEST_ASSERT_EQUAL_STRING("abcdefghijklmn7",
                             strrchr(f[2].text, ' ') + 1);
    TEST_ASSERT_EQUAL_STRING("8 add-ons want to scan; 4 can share it. Disable one of: "
                             "abcdefghijklmn0, abcdefghijklmn1, abcdefghijklmn2, "
                             "abcdefghijklmn3, abcdefghijklmn4, abcdefghijklmn5, "
                             "abcdefghijklmn6 or abcdefghijklmn7", f[2].text);
}

void test_check_levels_and_states(void)
{
    TEST_ASSERT_EQUAL_STRING("block", addon_bc_level_name(ADDON_BC_BLOCK));
    TEST_ASSERT_EQUAL_STRING("warn", addon_bc_level_name(ADDON_BC_WARN));
    TEST_ASSERT_EQUAL_STRING("info", addon_bc_level_name(ADDON_BC_INFO));

    /* the add-ons of GET /api/addons: only those installed and enabled count */
    addon_info_t list[8];
    addon_bc_env_t env = { true, false, false };

    memset(list, 0, sizeof(list));

    for (int i = 0; i < 8; i++)
    {
        snprintf(list[i].id, sizeof(list[i].id), "x%d", i);
        list[i].ble_scans = true;
    }

    list[0].state = ADDON_STATE_RUNNING;
    list[1].state = ADDON_STATE_LOADED;
    list[2].state = ADDON_STATE_ENABLED;
    list[3].state = ADDON_STATE_CRASHED;
    list[4].state = ADDON_STATE_SKIPPED;       /* five count: one too many */
    list[5].state = ADDON_STATE_DISABLED;
    list[6].state = ADDON_STATE_INVALID;
    list[7].state = ADDON_STATE_REMOVED;

    TEST_ASSERT_EQUAL(1, addon_ble_check_infos(list, 8, &env, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING(
        "5 add-ons want to scan; 4 can share it. Disable one of: "
        "x0, x1, x2, x3 or x4", f[0].text);

    list[4].state = ADDON_STATE_DISABLED;      /* now four */
    TEST_ASSERT_EQUAL(0, addon_ble_check_infos(list, 8, &env, f, ADDON_BC_MAX));

    list[0].ble_scans = false;                 /* an add-on that does not scan */
    list[4].state = ADDON_STATE_RUNNING;
    TEST_ASSERT_EQUAL(0, addon_ble_check_infos(list, 8, &env, f, ADDON_BC_MAX));
}

void test_check_json(void)
{
    static char buf[1024];
    addon_out_t o = { buf, sizeof(buf), 0 };
    addon_bc_env_t env = { false, false, true };

    addon_json_ble_check(&o, f, 0);
    buf[o.len] = '\0';
    TEST_ASSERT_EQUAL_STRING(",\"ble_check\":[]", buf);

    size_t n = addon_ble_check(add_on, make(1, 1), &env, f, ADDON_BC_MAX);

    TEST_ASSERT_EQUAL(2, n);
    o.len = 0;
    addon_json_ble_check(&o, f, n);
    buf[o.len] = '\0';
    TEST_ASSERT_EQUAL_STRING(
        ",\"ble_check\":[{\"level\":\"block\",\"text\":\"fridge needs Bluetooth, "
        "which is off (Bluetooth settings)\"},{\"level\":\"info\",\"text\":"
        "\"fridge stops hearing Bluetooth while someone is connected to the "
        "WiCAN's own Wi-Fi\"}]", buf);
}
