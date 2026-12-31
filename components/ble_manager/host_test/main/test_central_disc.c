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
 * @file test_central_disc.c
 * @brief Host tests for the central's discovery of everything (2026-12-31):
 *        the collector's limits (24 services, 128 entries, `more` set exactly
 *        when something was cut), its order, a service without
 *        characteristics, the properties passed through, a 16 bit uuid in air
 *        order, and the queue checks of a request that has no uuids.
 */
#include <string.h>

#include "unity.h"

#include "ble_manager_central_private.h"

static blm_disc_t s_d;

static void uuid_n(uint8_t u[16], uint8_t n)
{
    memset(u, 0, 16);
    u[0] = n;
    u[15] = 0xA5;
}

/* a service with @p nchr characteristics; false as soon as the collector refuses */
static bool fill_svc(uint8_t i, uint8_t nchr)
{
    uint8_t u[16];
    bool ok = true;

    uuid_n(u, i);
    ok = blm_disc_open_svc(&s_d, i);

    for (uint8_t c = 0; ok && c < nchr; c++)
    {
        uuid_n(u, (uint8_t)(100 + c));
        ok = blm_disc_add_chr(&s_d, u, 0x02, (uint16_t)(0x100 + c));
    }

    return ok;
}

static void test_disc_order_and_props(void)
{
    uint8_t s0[16], s1[16], s2[16], c0[16], c1[16], c2[16];

    uuid_n(s0, 1);
    uuid_n(s1, 2);
    uuid_n(s2, 3);
    uuid_n(c0, 10);
    uuid_n(c1, 11);
    uuid_n(c2, 12);
    blm_disc_clear(&s_d);
    TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, s0, 1, 9));
    TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, s1, 10, 10));      /* no characteristics */
    TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, s2, 11, 20));
    TEST_ASSERT_EQUAL(3, s_d.nsvc);
    TEST_ASSERT_EQUAL_UINT16(10, s_d.svc[1].start);
    TEST_ASSERT_EQUAL_UINT16(10, s_d.svc[1].end);
    TEST_ASSERT_EQUAL(0, s_d.n);                    /* services only, no entries yet */

    TEST_ASSERT_TRUE(blm_disc_open_svc(&s_d, 0));
    TEST_ASSERT_TRUE(blm_disc_add_chr(&s_d, c0, 0x12, 3));
    TEST_ASSERT_TRUE(blm_disc_add_chr(&s_d, c1, 0x0C, 5));
    TEST_ASSERT_TRUE(blm_disc_open_svc(&s_d, 1));
    TEST_ASSERT_TRUE(blm_disc_open_svc(&s_d, 2));
    TEST_ASSERT_TRUE(blm_disc_add_chr(&s_d, c2, 0xFF, 15));
    TEST_ASSERT_FALSE(s_d.more);
    TEST_ASSERT_EQUAL(6, s_d.n);

    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_SVC, s_d.e[0].kind);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(s0, s_d.e[0].uuid, 16);
    TEST_ASSERT_EQUAL_UINT16(1, s_d.e[0].handle);
    TEST_ASSERT_EQUAL_HEX8(0, s_d.e[0].props);
    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_CHR, s_d.e[1].kind);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(c0, s_d.e[1].uuid, 16);
    TEST_ASSERT_EQUAL_HEX8(0x12, s_d.e[1].props);
    TEST_ASSERT_EQUAL_UINT16(3, s_d.e[1].handle);
    TEST_ASSERT_EQUAL_HEX8(0x0C, s_d.e[2].props);
    TEST_ASSERT_EQUAL_UINT16(5, s_d.e[2].handle);
    /* the second service has none: the third follows at once */
    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_SVC, s_d.e[3].kind);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(s1, s_d.e[3].uuid, 16);
    TEST_ASSERT_EQUAL_UINT16(10, s_d.e[3].handle);
    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_SVC, s_d.e[4].kind);
    TEST_ASSERT_EQUAL_UINT8_ARRAY(s2, s_d.e[4].uuid, 16);
    TEST_ASSERT_EQUAL_HEX8(0xFF, s_d.e[5].props);
    TEST_ASSERT_EQUAL_UINT16(15, s_d.e[5].handle);

    TEST_ASSERT_FALSE(blm_disc_open_svc(&s_d, 3));  /* not a service found */
    TEST_ASSERT_FALSE(s_d.more);
}

static void test_disc_uuid16_air_order(void)
{
    const uint8_t raw[2] = { 0x0F, 0x18 };          /* 0x180F, as on the air */
    uint8_t air[16];
    uint16_t v = 0;

    TEST_ASSERT_TRUE(blm_cen_uuid_expand(raw, sizeof(raw), air));
    blm_disc_clear(&s_d);
    TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, air, 1, 5));
    TEST_ASSERT_TRUE(blm_disc_open_svc(&s_d, 0));
    TEST_ASSERT_TRUE(blm_disc_add_chr(&s_d, air, 0x10, 3));
    TEST_ASSERT_TRUE(blm_cen_uuid16(s_d.e[0].uuid, &v));
    TEST_ASSERT_EQUAL_HEX16(0x180F, v);
    TEST_ASSERT_EQUAL_HEX8(0x0F, s_d.e[1].uuid[12]);
    TEST_ASSERT_EQUAL_HEX8(0x18, s_d.e[1].uuid[13]);
    TEST_ASSERT_EQUAL_HEX8(0xFB, s_d.e[1].uuid[0]); /* the base's last octet */
}

static void test_disc_service_limit(void)
{
    uint8_t u[16];

    blm_disc_clear(&s_d);

    for (uint8_t i = 0; i < BLE_MANAGER_DISC_MAX_SVC; i++)
    {
        uuid_n(u, i);
        TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, u, (uint16_t)(i * 4 + 1),
                                          (uint16_t)(i * 4 + 4)));
    }

    /* exactly 24: nothing was cut */
    TEST_ASSERT_EQUAL(24, s_d.nsvc);
    TEST_ASSERT_FALSE(s_d.more);

    /* the 25th is cut and says so; the 24 stay */
    uuid_n(u, 99);
    TEST_ASSERT_FALSE(blm_disc_add_svc(&s_d, u, 500, 510));
    TEST_ASSERT_TRUE(s_d.more);
    TEST_ASSERT_EQUAL(24, s_d.nsvc);
    TEST_ASSERT_EQUAL_HEX8(23, s_d.svc[23].uuid[0]);
    TEST_ASSERT_FALSE(blm_disc_add_svc(&s_d, u, 500, 510));     /* and stays so */
    TEST_ASSERT_EQUAL(24, s_d.nsvc);
}

static void test_disc_entry_limit(void)
{
    uint8_t u[16];

    /* 128 entries exactly: 8 services with 15 characteristics each */
    blm_disc_clear(&s_d);

    for (uint8_t i = 0; i < 8; i++)
    {
        uuid_n(u, i);
        TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, u, (uint16_t)(i * 20 + 1),
                                          (uint16_t)(i * 20 + 20)));
        TEST_ASSERT_TRUE(fill_svc(i, 15));
    }

    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_MAX_ENTRIES, s_d.n);
    TEST_ASSERT_FALSE(s_d.more);                    /* full, but nothing left out */

    /* one more characteristic of the last service: cut */
    uuid_n(u, 200);
    TEST_ASSERT_FALSE(blm_disc_add_chr(&s_d, u, 0x02, 0x999));
    TEST_ASSERT_TRUE(s_d.more);
    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_MAX_ENTRIES, s_d.n);

    /* a ninth service after exactly 128 entries: its entry is cut */
    blm_disc_clear(&s_d);

    for (uint8_t i = 0; i < 9; i++)
    {
        uuid_n(u, i);
        TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, u, 1, 2));
    }

    for (uint8_t i = 0; i < 8; i++)
    {
        TEST_ASSERT_TRUE(fill_svc(i, 15));
    }

    TEST_ASSERT_FALSE(s_d.more);
    TEST_ASSERT_FALSE(blm_disc_open_svc(&s_d, 8));
    TEST_ASSERT_TRUE(s_d.more);
    TEST_ASSERT_EQUAL(BLE_MANAGER_DISC_MAX_ENTRIES, s_d.n);

    /* one entry short of the limit is not a cut */
    blm_disc_clear(&s_d);
    uuid_n(u, 1);
    TEST_ASSERT_TRUE(blm_disc_add_svc(&s_d, u, 1, 200));
    TEST_ASSERT_TRUE(fill_svc(0, 126));
    TEST_ASSERT_EQUAL(127, s_d.n);
    TEST_ASSERT_FALSE(s_d.more);
}

static void test_disc_clear(void)
{
    blm_disc_clear(&s_d);
    TEST_ASSERT_EQUAL(0, s_d.n);
    TEST_ASSERT_EQUAL(0, s_d.nsvc);
    TEST_ASSERT_FALSE(s_d.more);
    TEST_ASSERT_FALSE(blm_disc_open_svc(&s_d, 0));      /* nothing found: nothing to open */
    TEST_ASSERT_EQUAL(0, s_d.n);
}

/* a discovery names no uuids and is queued like a read: the same refusals */
static void test_disc_request_checks(void)
{
    blm_cen_opreq_t r = { .link_open = true, .up = true, .uuids = false, .queued = 0,
                          .kind = BLM_OP_DISCOVER, .mtu = 23 };

    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));
    r.queued = BLM_CEN_Q_MAX - 1;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));
    r.queued = BLM_CEN_Q_MAX;
    TEST_ASSERT_EQUAL(BLM_CEN_E_QUEUE, blm_cen_check_op(&r));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, blm_cen_esp_err(BLM_CEN_E_QUEUE));
    TEST_ASSERT_EQUAL_STRING("4 Bluetooth requests are waiting on this connection already",
                             blm_cen_sentence(BLM_CEN_E_QUEUE));
    r.queued = 0;
    r.up = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_NOT_UP, blm_cen_check_op(&r));
    TEST_ASSERT_EQUAL_STRING("that Bluetooth connection is not up",
                             blm_cen_sentence(BLM_CEN_E_NOT_UP));
    r.link_open = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_LINK, blm_cen_check_op(&r));
    TEST_ASSERT_EQUAL_STRING("that Bluetooth connection is not open",
                             blm_cen_sentence(BLM_CEN_E_LINK));

    /* the others still need their uuids */
    r.link_open = true;
    r.up = true;
    r.kind = BLM_OP_READ;
    TEST_ASSERT_EQUAL(BLM_CEN_E_UUID, blm_cen_check_op(&r));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth request needs a service and a characteristic uuid",
                             blm_cen_sentence(BLM_CEN_E_UUID));

    /* its statuses are the other requests' words */
    TEST_ASSERT_EQUAL_STRING("timeout", blm_cen_status_text(BLE_MANAGER_CERR_TIMEOUT));
    TEST_ASSERT_EQUAL_STRING("disconnected", blm_cen_status_text(BLE_MANAGER_CERR_DISCONNECTED));
    TEST_ASSERT_EQUAL_STRING("bluetooth_off", blm_cen_status_text(BLE_MANAGER_CERR_BT_OFF));
    TEST_ASSERT_EQUAL_STRING("cancelled", blm_cen_status_text(BLE_MANAGER_CERR_CANCELLED));
}

void run_central_disc_tests(void)
{
    RUN_TEST(test_disc_order_and_props);
    RUN_TEST(test_disc_uuid16_air_order);
    RUN_TEST(test_disc_service_limit);
    RUN_TEST(test_disc_entry_limit);
    RUN_TEST(test_disc_clear);
    RUN_TEST(test_disc_request_checks);
}
