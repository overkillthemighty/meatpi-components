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
 * @file test_usb.c
 * @brief usb.devices() (2026-12-31): the words for a device's class codes,
 *        speeds and endpoints, the BCD and ID text, the clamp on the snapshot's
 *        arrays, and the permission `usb.info` (parsed, in the manifest, in the
 *        list GET /api/addons gives, a permission an update adds; an unknown
 *        name is still refused).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble.h"
#include "addon_manager_private.h"
#include "addon_usb.h"

void test_usb_class_words(void)
{
    static const struct
    {
        uint8_t     cls;
        const char *word;
    } T[] =
    {
        { 0x01, "audio" }, { 0x02, "cdc" }, { 0x03, "hid" }, { 0x07, "printer" },
        { 0x08, "msc" }, { 0x09, "hub" }, { 0x0a, "cdc" }, { 0x0e, "video" },
        { 0xe0, "wireless" }, { 0xef, "misc" }, { 0xfe, "app" }, { 0xff, "vendor" },
        { 0x00, "other" }, { 0x04, "other" }, { 0x05, "other" }, { 0x06, "other" },
        { 0x0b, "other" }, { 0x0f, "other" }, { 0x10, "other" }, { 0xdc, "other" },
        { 0xfd, "other" },
    };

    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
    {
        TEST_ASSERT_EQUAL_STRING(T[i].word, addon_usb_class_word(T[i].cls));
    }
}

void test_usb_device_class_word(void)
{
    /* the device's own class when it has one */
    TEST_ASSERT_EQUAL_STRING("misc", addon_usb_device_class_word(0xef, 0x02));
    TEST_ASSERT_EQUAL_STRING("hub", addon_usb_device_class_word(0x09, 0x00));
    TEST_ASSERT_EQUAL_STRING("vendor", addon_usb_device_class_word(0xff, 0x03));

    /* class 0: the first interface's */
    TEST_ASSERT_EQUAL_STRING("cdc", addon_usb_device_class_word(0x00, 0x02));
    TEST_ASSERT_EQUAL_STRING("hid", addon_usb_device_class_word(0x00, 0x03));
    TEST_ASSERT_EQUAL_STRING("msc", addon_usb_device_class_word(0x00, 0x08));

    /* nothing to go by */
    TEST_ASSERT_EQUAL_STRING("other", addon_usb_device_class_word(0x00, 0x00));
    TEST_ASSERT_EQUAL_STRING("other", addon_usb_device_class_word(0x42, 0x03));
}

void test_usb_hex4(void)
{
    char t[5];

    addon_usb_hex4(0x239a, t);
    TEST_ASSERT_EQUAL_STRING("239a", t);
    addon_usb_hex4(0x4405, t);
    TEST_ASSERT_EQUAL_STRING("4405", t);
    addon_usb_hex4(0x0001, t);
    TEST_ASSERT_EQUAL_STRING("0001", t);
    addon_usb_hex4(0x0000, t);
    TEST_ASSERT_EQUAL_STRING("0000", t);
    addon_usb_hex4(0xffff, t);
    TEST_ASSERT_EQUAL_STRING("ffff", t);
    addon_usb_hex4(0xABCD, t);
    TEST_ASSERT_EQUAL_STRING("abcd", t);                    /* lower case */
}

void test_usb_bcd_text(void)
{
    char t[8];

    addon_usb_bcd_text(0x0200, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("2.00", t);
    addon_usb_bcd_text(0x0110, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("1.10", t);
    addon_usb_bcd_text(0x0100, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("1.00", t);
    addon_usb_bcd_text(0x0001, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("0.01", t);
    addon_usb_bcd_text(0x0000, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("0.00", t);
    addon_usb_bcd_text(0x0310, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("3.10", t);
    addon_usb_bcd_text(0x1234, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("12.34", t);

    /* the buffer's end is respected */
    addon_usb_bcd_text(0x0200, t, 3);
    TEST_ASSERT_EQUAL_STRING("2.", t);
}

void test_usb_speed_words(void)
{
    TEST_ASSERT_EQUAL_STRING("low", addon_usb_speed_word(1));
    TEST_ASSERT_EQUAL_STRING("full", addon_usb_speed_word(2));
    TEST_ASSERT_EQUAL_STRING("high", addon_usb_speed_word(3));
    TEST_ASSERT_EQUAL_STRING("unknown", addon_usb_speed_word(0));
    TEST_ASSERT_EQUAL_STRING("unknown", addon_usb_speed_word(4));
    TEST_ASSERT_EQUAL_STRING("unknown", addon_usb_speed_word(5));
    TEST_ASSERT_EQUAL_STRING("unknown", addon_usb_speed_word(255));
}

void test_usb_endpoint_words(void)
{
    TEST_ASSERT_EQUAL_STRING("in", addon_usb_ep_dir_word(0x81));
    TEST_ASSERT_EQUAL_STRING("in", addon_usb_ep_dir_word(0x80));
    TEST_ASSERT_EQUAL_STRING("out", addon_usb_ep_dir_word(0x02));
    TEST_ASSERT_EQUAL_STRING("out", addon_usb_ep_dir_word(0x00));
    TEST_ASSERT_EQUAL_STRING("in", addon_usb_ep_dir_word(0xff));

    TEST_ASSERT_EQUAL_STRING("control", addon_usb_ep_type_word(0x00));
    TEST_ASSERT_EQUAL_STRING("iso", addon_usb_ep_type_word(0x01));
    TEST_ASSERT_EQUAL_STRING("bulk", addon_usb_ep_type_word(0x02));
    TEST_ASSERT_EQUAL_STRING("interrupt", addon_usb_ep_type_word(0x03));
    /* the sync and usage bits above the type do not matter */
    TEST_ASSERT_EQUAL_STRING("iso", addon_usb_ep_type_word(0x0d));
    TEST_ASSERT_EQUAL_STRING("interrupt", addon_usb_ep_type_word(0xff));
    TEST_ASSERT_EQUAL_STRING("bulk", addon_usb_ep_type_word(0x82));
}

void test_usb_shown_clamp(void)
{
    TEST_ASSERT_EQUAL(0, addon_usb_shown(0, 8));
    TEST_ASSERT_EQUAL(3, addon_usb_shown(3, 8));
    TEST_ASSERT_EQUAL(8, addon_usb_shown(8, 8));
    TEST_ASSERT_EQUAL(8, addon_usb_shown(9, 8));
    TEST_ASSERT_EQUAL(8, addon_usb_shown(255, 8));
    TEST_ASSERT_EQUAL(4, addon_usb_shown(255, 4));
    TEST_ASSERT_EQUAL(0, addon_usb_shown(5, 0));
}

/* ---- the permission ---------------------------------------------------------------------- */

static addon_manifest_t m;
static char err[160];

static esp_err_t mparse(const char *perms)
{
    char json[320];

    snprintf(json, sizeof(json), "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[%s]}", perms);
    return addon_manifest_parse(json, strlen(json), &m, err, sizeof(err));
}

void test_usb_permission_parsed(void)
{
    addon_perms_t p;

    memset(&p, 0, sizeof(p));
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "usb.info"));
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_USB_INFO, p.bits);
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "usb.info"));       /* twice: once */
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_USB_INFO, p.bits);

    /* a bit of its own: not any other permission's */
    TEST_ASSERT_TRUE(ADDON_PERM_USB_INFO != ADDON_PERM_PUBLISH);
    TEST_ASSERT_TRUE(ADDON_PERM_USB_INFO != ADDON_PERM_BLE_CONNECT);
    TEST_ASSERT_TRUE(ADDON_PERM_USB_INFO != ADDON_PERM_SERIAL);
    TEST_ASSERT_FALSE(addon_perm_ble_state_ok(&p));
    TEST_ASSERT_FALSE(addon_perm_serial_ok(&p, 1, 1));
}

void test_usb_permission_manifest(void)
{
    char name[24];

    TEST_ASSERT_EQUAL(ESP_OK, mparse("\"usb.info\""));
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_USB_INFO, m.perms.bits);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("usb.info", name);
    TEST_ASSERT_FALSE(addon_perm_name(&m.perms, 1, name, sizeof(name)));

    /* with others, after them (the list GET /api/addons gives) */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("\"usb.info\",\"ble.connect\",\"serial\",\"publish\""));
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_USB_INFO | ADDON_PERM_BLE_CONNECT | ADDON_PERM_SERIAL |
                            ADDON_PERM_PUBLISH, m.perms.bits);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("serial", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("ble.connect", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 2, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("publish", name);
    TEST_ASSERT_TRUE(addon_perm_name(&m.perms, 3, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("usb.info", name);

    /* default deny: no word, no bit */
    TEST_ASSERT_EQUAL(ESP_OK, mparse("\"ble.connect\",\"serial\""));
    TEST_ASSERT_EQUAL_HEX16(0, m.perms.bits & ADDON_PERM_USB_INFO);
    TEST_ASSERT_EQUAL(ESP_OK, mparse(""));
    TEST_ASSERT_EQUAL_HEX16(0, m.perms.bits);
}

void test_usb_permission_unknown_names_still_refused(void)
{
    static const char *const BAD[] =
    {
        "usb", "usb.", "usb.inf", "usb.info ", "USB.INFO", "usb.Info",
        "usb.read", "usb.devices", "usb.info.x", "usb:info",
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        char list[48];
        char want[96];

        snprintf(list, sizeof(list), "\"%s\"", BAD[i]);
        snprintf(want, sizeof(want), "permission \"%s\" is not known", BAD[i]);
        TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG, mparse(list), list);
        TEST_ASSERT_EQUAL_STRING(want, err);
    }

    /* one good and one bad: the manifest is refused as a whole */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, mparse("\"usb.info\",\"usb.nope\""));
    TEST_ASSERT_EQUAL_STRING("permission \"usb.nope\" is not known", err);
}

void test_usb_permission_api(void)
{
    const char *const ok[] = { "usb.info", "store" };
    const char *const bad[] = { "usb.info", "usb" };
    addon_perms_t p;
    char why[96];

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(ok, 2, &p, why, sizeof(why)));
    TEST_ASSERT_EQUAL_HEX16(ADDON_PERM_USB_INFO | ADDON_PERM_STORE, p.bits);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      addon_manager_perms_parse(bad, 2, &p, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("permission \"usb\" is not known", why);

    /* an update that adds it names it; it is not part of any ble permission */
    addon_perms_t old;
    addon_perms_t neu;
    char out[64];
    const char *const o[] = { "ble.connect", "publish" };
    const char *const n[] = { "ble.connect", "publish", "usb.info" };

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(o, 2, &old, why, sizeof(why)));
    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(n, 3, &neu, why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, addon_manager_perms_added(&old, &neu, out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("usb.info", out);
    TEST_ASSERT_EQUAL(0, addon_manager_perms_added(&neu, &old, out, sizeof(out)));
}
