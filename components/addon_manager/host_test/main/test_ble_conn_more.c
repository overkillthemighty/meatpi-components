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
 * @file test_ble_conn_more.c
 * @brief Bluetooth connections of add-ons, the manifest and the lists (2026-12-30):
 *        the permission `ble.connect`, the manifest's `connect` rules with their
 *        sentences, the defaults without a block, the connection rows of the
 *        combination check and the connection fields of GET /api/addons.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble_conn.h"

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

static void refused(const char *block, const char *perms, const char *sentence)
{
    TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, mparse(block, perms), block);
    TEST_ASSERT_EQUAL_STRING(sentence, err);
    /* the slot's detail holds the sentence whole (it was 64: cut at "is not as") */
    TEST_ASSERT_TRUE(strlen(sentence) < ADDON_DETAIL_LEN);
}

void test_conn_permission(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.connect\""));
    TEST_ASSERT_TRUE(addon_perm_ble_connect_ok(&m.perms));
    TEST_ASSERT_TRUE(addon_perm_ble_state_ok(&m.perms));     /* it includes ble.state */
    TEST_ASSERT_FALSE(addon_perm_ble_scan_ok(&m.perms));     /* and is no scan */
    TEST_ASSERT_FALSE(addon_manifest_ble_scans(&m));

    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.scan\""));
    TEST_ASSERT_FALSE(addon_perm_ble_connect_ok(&m.perms));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.state\""));
    TEST_ASSERT_FALSE(addon_perm_ble_connect_ok(&m.perms));
    TEST_ASSERT_FALSE(addon_perm_ble_connect_ok(NULL));

    /* listed in order: state, scan, connect */
    char name[24];

    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.connect\",\"ble.scan\",\"sd\""));
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 2, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.connect", name);
}

void test_conn_manifest_modes_and_defaults(void)
{
    /* no block: the permission means a lease of 20 s every 60 s */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.connect\""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_LEASE, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL_UINT16(20, addon_manifest_ble_lease_s(&m));
    TEST_ASSERT_EQUAL_UINT16(60, addon_manifest_ble_every_s(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", "\"ble.scan\""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_NONE, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("", ""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_NONE, addon_manifest_ble_conn(&m));

    /* the block says it */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"connect\":\"lease\",\"lease_s\":15,\"every_s\":15}",
                                     "\"ble.connect\""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_LEASE, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL_UINT16(15, addon_manifest_ble_lease_s(&m));
    TEST_ASSERT_EQUAL_UINT16(15, addon_manifest_ble_every_s(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"connect\":\"long\"}", "\"ble.connect\""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_LONG, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL_UINT16(20, addon_manifest_ble_lease_s(&m));   /* not given: the defaults */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"scan\":true,\"connect\":\"lease\"}",
                                     "\"ble.scan\",\"ble.connect\""));
    TEST_ASSERT_TRUE(addon_manifest_ble_scans(&m));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_LEASE, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"connect\":\"none\"}", ""));
    TEST_ASSERT_EQUAL(ADDON_BLE_CONN_NONE, addon_manifest_ble_conn(&m));
    TEST_ASSERT_EQUAL(ESP_OK, mparse("{\"connect\":\"lease\",\"lease_s\":60,\"every_s\":60}",
                                     "\"ble.connect\""));
}

void test_conn_manifest_refusals(void)
{
    refused("{\"connect\":\"lease\"}", "",
            "ble.connect is \"lease\" but the permission ble.connect is not asked for");
    refused("{\"connect\":\"long\"}", "\"ble.state\"",
            "ble.connect is \"long\" but the permission ble.connect is not asked for");
    refused("{\"connect\":\"none\"}", "\"ble.connect\"",
            "ble.connect is \"none\" but the permission ble.connect is asked for");
    refused("{\"scan\":false}", "\"ble.connect\"",
            "ble.connect is \"none\" but the permission ble.connect is asked for");
    refused("{}", "\"ble.connect\"",
            "ble.connect is \"none\" but the permission ble.connect is asked for");
    /* the scan's own rule still comes first when both are wrong */
    refused("{\"scan\":true,\"connect\":\"lease\"}", "",
            "ble.scan is true but the permission ble.scan is not asked for");
    refused("{\"connect\":\"lease\",\"lease_s\":30,\"every_s\":10}", "\"ble.connect\"",
            "ble.every_s must not be less than ble.lease_s");
    refused("{\"connect\":\"sometimes\"}", "\"ble.connect\"",
            "ble.connect must be \"none\", \"lease\" or \"long\"");
}

/* ---- the combination check ------------------------------------------------------------------ */

static addon_bc_addon_t a[ADDON_MAX];
static addon_bc_finding_t f[ADDON_BC_MAX];

/* modes: 'n' none, 's' scan, 'l' lease, 'L' long, 'b' scan and lease */
static size_t make(const char *modes)
{
    static const char *const ID[] = { "ridgid", "hrm", "scale", "tpms", "a5", "a6", "a7", "a8" };
    size_t n = strlen(modes);

    for (size_t i = 0; i < n; i++)
    {
        snprintf(a[i].id, sizeof(a[i].id), "%s", ID[i]);
        a[i].scan = modes[i] == 's' || modes[i] == 'b';
        a[i].conn = (modes[i] == 'l' || modes[i] == 'b') ? ADDON_BLE_CONN_LEASE
                  : (modes[i] == 'L') ? ADDON_BLE_CONN_LONG : ADDON_BLE_CONN_NONE;
    }

    return n;
}

static const addon_bc_env_t GOOD = { true, false, false };

void test_conn_check_clean_and_off(void)
{
    TEST_ASSERT_EQUAL(0, addon_ble_check(a, make("lL"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(0, addon_ble_check(a, make("LL"), &GOOD, f, ADDON_BC_MAX));
    /* leases only */
    TEST_ASSERT_EQUAL(0, addon_ble_check(a, make("lll"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(0, addon_ble_check(a, make("sn"), &GOOD, f, ADDON_BC_MAX));

    /* Bluetooth off: connectors need it too, scanners and connectors named together */
    addon_bc_env_t off = { false, false, false };

    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("bsln"), &off, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING(
        "ridgid, hrm and scale need Bluetooth, which is off (Bluetooth settings)", f[0].text);
}

void test_conn_check_lean_and_ap(void)
{
    addon_bc_env_t lean = { true, true, false };

    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("nl"), &lean, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL_STRING("hrm needs Bluetooth connections, which need the full Bluetooth "
                             "RAM profile (Bluetooth settings), then a restart", f[0].text);

    /* a scanner and a connector: both rows, scan first */
    TEST_ASSERT_EQUAL(2, addon_ble_check(a, make("sL"), &lean, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING("ridgid needs the full Bluetooth RAM profile (Bluetooth "
                             "settings), then a restart", f[0].text);
    TEST_ASSERT_EQUAL_STRING("hrm needs Bluetooth connections, which need the full Bluetooth "
                             "RAM profile (Bluetooth settings), then a restart", f[1].text);

    addon_bc_env_t ap = { true, false, true };

    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("nlL"), &ap, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_INFO, f[0].level);
    TEST_ASSERT_EQUAL_STRING("hrm and scale lose their Bluetooth connection while someone is "
                             "connected to the WiCAN's own Wi-Fi", f[0].text);
    TEST_ASSERT_EQUAL(2, addon_ble_check(a, make("slL"), &ap, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING("ridgid stops hearing Bluetooth while someone is connected to "
                             "the WiCAN's own Wi-Fi", f[0].text);
    TEST_ASSERT_EQUAL_STRING("hrm and scale lose their Bluetooth connection while someone is "
                             "connected to the WiCAN's own Wi-Fi", f[1].text);
}

void test_conn_check_long_rows(void)
{
    /* three long ones: 2 can be held */
    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("LLL"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL_STRING("3 add-ons want a long Bluetooth connection; 2 can be held. "
                             "Disable one of: ridgid, hrm or scale", f[0].text);
    /* leases are not counted in it, and add no warning to the block */
    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("LLLl"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING("3 add-ons want a long Bluetooth connection; 2 can be held. "
                             "Disable one of: ridgid, hrm or scale", f[0].text);

    /* a long and two leases: the leases may be refused while it is open */
    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("Lll"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_WARN, f[0].level);
    TEST_ASSERT_EQUAL_STRING("ridgid, hrm and scale share 2 Bluetooth connections with leases; a "
                             "connect may be refused while the others are open", f[0].text);
    /* two long and a lease: the same */
    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("LLl"), &GOOD, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL(ADDON_BC_WARN, f[0].level);
    /* one long and one lease fit in 2: nothing to say */
    TEST_ASSERT_EQUAL(0, addon_ble_check(a, make("Ll"), &GOOD, f, ADDON_BC_MAX));
    /* a scanner that also leases counts as a lease */
    TEST_ASSERT_EQUAL(1, addon_ble_check(a, make("Lbl"), &GOOD, f, ADDON_BC_MAX));
}

void test_conn_check_all_rows_fit(void)
{
    /* every row at once: 8 add-ons, 5 of them long, 3 scanning */
    addon_bc_env_t bad = { false, true, true };
    size_t n = addon_ble_check(a, make("LLLLLsss"), &bad, f, ADDON_BC_MAX);

    TEST_ASSERT_EQUAL(ADDON_BC_MAX >= 6 ? 6 : ADDON_BC_MAX, n);
    TEST_ASSERT_EQUAL(ADDON_BC_BLOCK, f[0].level);
    TEST_ASSERT_EQUAL(ADDON_BC_INFO, f[n - 1].level);

    /* the worst text: 8 ids of 15 characters, whole in the 400 */
    char id15[ADDON_ID_LEN];

    memset(id15, 'x', sizeof(id15));
    id15[ADDON_ID_LEN - 1] = '\0';

    for (size_t i = 0; i < ADDON_MAX; i++)
    {
        memcpy(a[i].id, id15, sizeof(a[i].id));
        a[i].scan = false;
        a[i].conn = ADDON_BLE_CONN_LONG;
    }

    n = addon_ble_check(a, ADDON_MAX, &bad, f, ADDON_BC_MAX);
    TEST_ASSERT_GREATER_THAN(0, n);

    for (size_t i = 0; i < n; i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(strlen(f[i].text) < ADDON_BC_TEXT - 1, f[i].text);
    }

    TEST_ASSERT_NOT_NULL(strstr(f[2].text, "Disable one of: xxxxxxxxxxxxxxx, "));
    TEST_ASSERT_EQUAL('x', f[2].text[strlen(f[2].text) - 1]);   /* the last name is whole */

    /* the infos path carries the mode of each add-on */
    addon_info_t list[2];

    memset(list, 0, sizeof(list));
    snprintf(list[0].id, sizeof(list[0].id), "ridgid");
    list[0].state = ADDON_STATE_RUNNING;
    list[0].ble_conn = ADDON_BLE_CONN_LEASE;
    snprintf(list[1].id, sizeof(list[1].id), "old");
    list[1].state = ADDON_STATE_DISABLED;
    list[1].ble_conn = ADDON_BLE_CONN_LONG;
    addon_bc_env_t lean = { true, true, false };

    TEST_ASSERT_EQUAL(1, addon_ble_check_infos(list, 2, &lean, f, ADDON_BC_MAX));
    TEST_ASSERT_EQUAL_STRING("ridgid needs Bluetooth connections, which need the full "
                             "Bluetooth RAM profile (Bluetooth settings), then a restart",
                             f[0].text);
}

/* ---- GET /api/addons ----------------------------------------------------------------- */

void test_conn_list_fields(void)
{
    static char buf[4096];
    addon_info_t i;
    addon_hooks_view_t v;
    addon_out_t o = { buf, sizeof(buf), 0 };

    memset(&i, 0, sizeof(i));
    memset(&v, 0, sizeof(v));
    snprintf(i.id, sizeof(i.id), "ridgid");
    i.state = ADDON_STATE_RUNNING;

    /* ble.scan without ble.connect: the v1 object, nothing more */
    i.perms.bits = ADDON_PERM_BLE_SCAN;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &i, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"errors\":0}"));
    TEST_ASSERT_NULL(strstr(buf, "connects"));

    i.perms.bits = ADDON_PERM_BLE_CONNECT;
    i.ble_connected = true;
    i.ble_connects = 12;
    i.ble_connect_fails = 3;
    i.ble_notifies_dropped = 40;
    o.len = 0;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &i, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, ",\"ble\":{\"scanning\":false,\"reports\":0,"
                                     "\"dropped\":0,\"errors\":0,\"connected\":true,"
                                     "\"connects\":12,\"connect_fails\":3,"
                                     "\"notifies_dropped\":40}"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"permissions\":[\"ble.connect\"]"));

    i.ble_connected = false;
    o.len = 0;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &i, &v, true));
    buf[o.len] = '\0';
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"connected\":false,\"connects\":12"));
}
