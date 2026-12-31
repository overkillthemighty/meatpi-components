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
 * @file test_main.c
 * @brief Host suite for usb_eth_host_detail_core.c (2026-12-31): the
 *        attached-device snapshot, its string sanitising and the cut at
 *        8 interfaces / 4 endpoints.
 */
#include <string.h>

#include "unity.h"

#include "usb_eth_host_detail_core.h"

void setUp(void)
{
}

void tearDown(void)
{
}

void test_str_plain_and_empty(void)
{
    char b[16];

    usb_eth_host_detail_str(b, sizeof(b), "u-blox 7");
    TEST_ASSERT_EQUAL_STRING("u-blox 7", b);
    usb_eth_host_detail_str(b, sizeof(b), "");
    TEST_ASSERT_EQUAL_STRING("", b);
    memset(b, 'x', sizeof(b));
    usb_eth_host_detail_str(b, sizeof(b), NULL);
    TEST_ASSERT_EQUAL_STRING("", b);
}

void test_str_non_printable_becomes_question_mark(void)
{
    char b[16];

    usb_eth_host_detail_str(b, sizeof(b), "a\tb\x7f" "c\xc3\xa9\x1f");
    TEST_ASSERT_EQUAL_STRING("a?b?c???", b);
    /* space and tilde are the printable edges */
    usb_eth_host_detail_str(b, sizeof(b), " ~");
    TEST_ASSERT_EQUAL_STRING(" ~", b);
}

void test_str_truncates_and_terminates(void)
{
    char b[6];

    usb_eth_host_detail_str(b, sizeof(b), "abcdefghij");
    TEST_ASSERT_EQUAL_STRING("abcde", b);
    TEST_ASSERT_EQUAL_UINT8(0, b[5]);
    /* exactly n-1 characters fits, n characters is cut */
    usb_eth_host_detail_str(b, sizeof(b), "abcde");
    TEST_ASSERT_EQUAL_STRING("abcde", b);
    usb_eth_host_detail_str(b, 1, "abc");
    TEST_ASSERT_EQUAL_STRING("", b);
}

static void begin(usb_eth_host_device_detail_t *d, uint8_t interfaces)
{
    memset(d, 0xAA, sizeof(*d));
    usb_eth_host_detail_begin(d, 0x1546, 0x01A7, 0x0200, 0x0100, 0, 0, 0,
                              2, 1, interfaces, "Maker", "GNSS");
}

void test_begin_copies_the_descriptor_fields(void)
{
    usb_eth_host_device_detail_t d;

    begin(&d, 2);
    TEST_ASSERT_EQUAL_HEX16(0x1546, d.vid);
    TEST_ASSERT_EQUAL_HEX16(0x01A7, d.pid);
    TEST_ASSERT_EQUAL_HEX16(0x0200, d.bcd_usb);
    TEST_ASSERT_EQUAL_HEX16(0x0100, d.bcd_device);
    TEST_ASSERT_EQUAL_UINT8(2, d.speed);
    TEST_ASSERT_EQUAL_UINT8(1, d.configs);
    TEST_ASSERT_EQUAL_UINT8(2, d.interfaces);
    TEST_ASSERT_FALSE(d.more_interfaces);
    TEST_ASSERT_EQUAL_STRING("Maker", d.manufacturer);
    TEST_ASSERT_EQUAL_STRING("GNSS", d.product);
    /* the interface slots start clean */
    TEST_ASSERT_EQUAL_UINT8(0, d.intf[0].endpoints);
    TEST_ASSERT_EQUAL_STRING("", d.intf[7].driver);
}

void test_begin_long_names_are_cut_to_47(void)
{
    usb_eth_host_device_detail_t d;
    char name[80];

    memset(name, 'n', sizeof(name) - 1);
    name[sizeof(name) - 1] = '\0';
    usb_eth_host_detail_begin(&d, 1, 2, 0, 0, 0, 0, 0, 3, 1, 1, name, name);
    TEST_ASSERT_EQUAL_UINT(47, strlen(d.manufacturer));
    TEST_ASSERT_EQUAL_UINT(47, strlen(d.product));
}

void test_interface_count_cut_flag(void)
{
    usb_eth_host_device_detail_t d;

    begin(&d, USB_ETH_HOST_DETAIL_INTF);
    TEST_ASSERT_FALSE(d.more_interfaces);
    begin(&d, USB_ETH_HOST_DETAIL_INTF + 1);
    TEST_ASSERT_TRUE(d.more_interfaces);
    TEST_ASSERT_EQUAL_UINT8(9, d.interfaces);
}

void test_add_intf_slots_and_cut(void)
{
    usb_eth_host_device_detail_t d;

    begin(&d, 9);
    for (uint8_t i = 0; i < USB_ETH_HOST_DETAIL_INTF; i++)
    {
        TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, i, i, 0, 0xFF, 1, 2,
                                                      0, NULL, 0, NULL));
    }
    TEST_ASSERT_EQUAL_UINT8(7, d.intf[7].number);
    TEST_ASSERT_FALSE(usb_eth_host_detail_add_intf(&d, 8, 8, 0, 0xFF, 1, 2,
                                                   0, NULL, 0, NULL));
    TEST_ASSERT_TRUE(d.more_interfaces);
    TEST_ASSERT_EQUAL_UINT8(9, d.interfaces);
}

void test_endpoint_copy_and_cut(void)
{
    usb_eth_host_device_detail_t d;
    usb_eth_host_ep_t eps[USB_ETH_HOST_DETAIL_EP] = {
        { 0x81, 0x03, 8 }, { 0x02, 0x02, 64 }, { 0x82, 0x02, 512 },
        { 0x03, 0x01, 1023 },
    };

    begin(&d, 1);
    /* the device says 6 endpoints, 4 were parsed: bNumEndpoints is kept */
    TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, 0, 1, 0, 0x0A, 0, 0,
                                                  6, eps, 4, NULL));
    TEST_ASSERT_EQUAL_UINT8(6, d.intf[0].endpoints);
    TEST_ASSERT_EQUAL_HEX8(0x81, d.intf[0].ep[0].addr);
    TEST_ASSERT_EQUAL_HEX8(0x03, d.intf[0].ep[0].attr);
    TEST_ASSERT_EQUAL_UINT16(8, d.intf[0].ep[0].max_packet);
    TEST_ASSERT_EQUAL_HEX8(0x03, d.intf[0].ep[3].addr);
    TEST_ASSERT_EQUAL_UINT16(1023, d.intf[0].ep[3].max_packet);
    TEST_ASSERT_EQUAL_UINT8(1, d.intf[0].number);
    TEST_ASSERT_EQUAL_HEX8(0x0A, d.intf[0].cls);
}

void test_endpoint_extra_parsed_are_ignored(void)
{
    usb_eth_host_device_detail_t d;
    usb_eth_host_ep_t eps[6] = {
        { 0x81, 3, 8 }, { 0x02, 2, 64 }, { 0x82, 2, 64 }, { 0x03, 2, 64 },
        { 0x83, 2, 64 }, { 0x04, 2, 64 },
    };

    begin(&d, 1);
    /* n_eps above the 4 slots, and above bNumEndpoints: never past either */
    TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, 0, 0, 0, 0xFF, 0, 0,
                                                  2, eps, 6, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x02, d.intf[0].ep[1].addr);
    TEST_ASSERT_EQUAL_HEX8(0, d.intf[0].ep[2].addr);
    TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, 1, 1, 0, 0xFF, 0, 0,
                                                  6, eps, 6, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x03, d.intf[1].ep[3].addr);
}

void test_intf_without_driver_and_long_driver(void)
{
    usb_eth_host_device_detail_t d;

    begin(&d, 2);
    TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, 0, 0, 0, 8, 6, 80,
                                                  2, NULL, 0, NULL));
    TEST_ASSERT_EQUAL_STRING("", d.intf[0].driver);
    TEST_ASSERT_EQUAL_UINT8(0, d.intf[0].ep[0].addr);
    TEST_ASSERT_TRUE(usb_eth_host_detail_add_intf(&d, 1, 1, 0, 2, 2, 1, 0,
                                                  NULL, 0,
                                                  "cdc_acm_driver_name_long"));
    TEST_ASSERT_EQUAL_STRING("cdc_acm_driver_", d.intf[1].driver);
    TEST_ASSERT_EQUAL_UINT(15, strlen(d.intf[1].driver));
}

void app_main(void)
{
    UNITY_BEGIN();

    RUN_TEST(test_str_plain_and_empty);
    RUN_TEST(test_str_non_printable_becomes_question_mark);
    RUN_TEST(test_str_truncates_and_terminates);
    RUN_TEST(test_begin_copies_the_descriptor_fields);
    RUN_TEST(test_begin_long_names_are_cut_to_47);
    RUN_TEST(test_interface_count_cut_flag);
    RUN_TEST(test_add_intf_slots_and_cut);
    RUN_TEST(test_endpoint_copy_and_cut);
    RUN_TEST(test_endpoint_extra_parsed_are_ignored);
    RUN_TEST(test_intf_without_driver_and_long_driver);

    UNITY_END();
}
