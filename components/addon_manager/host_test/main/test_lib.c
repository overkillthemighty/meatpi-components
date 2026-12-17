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
 * @file test_lib.c
 * @brief The add-ons' helpers: each CRC against its check value and
 *        chained, the constant-time compare, the audit rate and detail.
 */
#include <string.h>

#include "unity.h"

#include "addon_lib.h"

static const uint8_t CHECK[] = "123456789";

void test_lib_crc(void)
{
    /* the catalogue's check values, over "123456789" */
    TEST_ASSERT_EQUAL_HEX32(0x29B1, addon_crc(ADDON_CRC_CCITT16, CHECK, 9,
                                              addon_crc_init(ADDON_CRC_CCITT16)));
    TEST_ASSERT_EQUAL_HEX32(0x4B37, addon_crc(ADDON_CRC_MODBUS16, CHECK, 9,
                                              addon_crc_init(ADDON_CRC_MODBUS16)));
    TEST_ASSERT_EQUAL_HEX32(0xCBF43926u, addon_crc(ADDON_CRC_CRC32, CHECK, 9,
                                                   addon_crc_init(ADDON_CRC_CRC32)));

    /* a Modbus RTU frame: read 2 holding registers of unit 1 */
    static const uint8_t RTU[] = { 0x01, 0x03, 0x00, 0x00, 0x00, 0x02 };

    TEST_ASSERT_EQUAL_HEX32(0x0BC4, addon_crc(ADDON_CRC_MODBUS16, RTU, 6, 0xFFFF));

    /* chained: the CRC of a then b is crc(b, crc(a)) */
    for (addon_crc_kind_t k = ADDON_CRC_CCITT16; k < ADDON_CRC_UNKNOWN; k++)
    {
        uint32_t whole = addon_crc(k, CHECK, 9, addon_crc_init(k));

        for (size_t cut = 0; cut <= 9; cut++)
        {
            uint32_t a = addon_crc(k, CHECK, cut, addon_crc_init(k));

            TEST_ASSERT_EQUAL_HEX32(whole, addon_crc(k, CHECK + cut, 9 - cut, a));
        }
    }

    /* nothing: the start itself */
    TEST_ASSERT_EQUAL_HEX32(0xFFFF, addon_crc(ADDON_CRC_CCITT16, NULL, 5, 0xFFFF));
    TEST_ASSERT_EQUAL_HEX32(0, addon_crc(ADDON_CRC_CRC32, CHECK, 0, 0));

    /* the names */
    TEST_ASSERT_EQUAL(ADDON_CRC_CCITT16, addon_crc_kind("ccitt16"));
    TEST_ASSERT_EQUAL(ADDON_CRC_MODBUS16, addon_crc_kind("modbus16"));
    TEST_ASSERT_EQUAL(ADDON_CRC_CRC32, addon_crc_kind("crc32"));
    TEST_ASSERT_EQUAL(ADDON_CRC_UNKNOWN, addon_crc_kind("CRC32"));
    TEST_ASSERT_EQUAL(ADDON_CRC_UNKNOWN, addon_crc_kind(""));
    TEST_ASSERT_EQUAL(ADDON_CRC_UNKNOWN, addon_crc_kind(NULL));
    TEST_ASSERT_EQUAL(0, addon_crc(ADDON_CRC_UNKNOWN, CHECK, 9, 0));
}

void test_lib_ct_equal_and_audit(void)
{
    static const uint8_t A[] = { 1, 2, 3, 4 };
    static const uint8_t B[] = { 1, 2, 3, 5 };

    TEST_ASSERT_TRUE(addon_ct_equal(A, 4, A, 4));
    TEST_ASSERT_FALSE(addon_ct_equal(A, 4, B, 4));
    TEST_ASSERT_FALSE(addon_ct_equal(A, 4, A, 3));   /* lengths differ */
    TEST_ASSERT_TRUE(addon_ct_equal(A, 0, B, 0));    /* both empty */
    TEST_ASSERT_FALSE(addon_ct_equal(NULL, 0, B, 0));

    /* one record per 10 s per add-on: the first at once */
    int64_t last = 0;

    TEST_ASSERT_TRUE(addon_audit_take(&last, 5000));
    TEST_ASSERT_FALSE(addon_audit_take(&last, 5001));
    TEST_ASSERT_FALSE(addon_audit_take(&last, 14999));
    TEST_ASSERT_TRUE(addon_audit_take(&last, 15000));
    TEST_ASSERT_EQUAL_INT64(15000, last);

    /* at boot's first millisecond, the next still waits 10 s */
    last = 0;
    TEST_ASSERT_TRUE(addon_audit_take(&last, 0));
    TEST_ASSERT_FALSE(addon_audit_take(&last, 9000));

    char d[32];

    addon_audit_detail(d, sizeof(d), "cmd", "unlock from !a1b2");
    TEST_ASSERT_EQUAL_STRING("cmd: unlock from !a1b2", d);
    addon_audit_detail(d, sizeof(d), "lockout", "");
    TEST_ASSERT_EQUAL_STRING("lockout", d);
    addon_audit_detail(d, sizeof(d), "cmd", "a detail far longer than the record");
    TEST_ASSERT_EQUAL(31, strlen(d));
}
