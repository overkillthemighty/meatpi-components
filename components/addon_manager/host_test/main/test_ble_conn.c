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
 * @file test_ble_conn.c
 * @brief Bluetooth connections of add-ons (2026-12-30, addon_ble_conn_core.c):
 *        the timing of a lease and of every_s, the gate that refuses a connect,
 *        the words for how a link ended and a connect failed, the event queue
 *        (replace, make room, full), the requests waiting, the subscriptions,
 *        the address-type hints, the options and their sentences, the manifest
 *        rules of `ble.connect`, the connection rows of the combination check
 *        and the `ble` object of GET /api/addons.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_ble_conn.h"

static char err[160];

/* ---- timing ----------------------------------------------------------------------- */

void test_conn_every_timing(void)
{
    /* never connected: now */
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(-1, 5000, 60));
    /* a "long" connection has no every_s (the glue passes 0): never a wait */
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(1000, 1000, 0));
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(1000, 500, 0));
    /* just began: the whole period, rounded up */
    TEST_ASSERT_EQUAL_UINT32(60, addon_conn_every_wait_s(1000, 1000, 60));
    TEST_ASSERT_EQUAL_UINT32(60, addon_conn_every_wait_s(1000, 1001, 60));
    TEST_ASSERT_EQUAL_UINT32(1, addon_conn_every_wait_s(0, 59000, 60));
    TEST_ASSERT_EQUAL_UINT32(1, addon_conn_every_wait_s(0, 59999, 60));
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(0, 60000, 60));
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(0, 90000, 60));
    TEST_ASSERT_EQUAL_UINT32(42, addon_conn_every_wait_s(0, 18000, 60));
    /* a first attempt at time 0 counts (millis starts there): -1 is the only none */
    TEST_ASSERT_EQUAL_UINT32(15, addon_conn_every_wait_s(0, 0, 15));
    /* the clock went back: as if no time passed */
    TEST_ASSERT_EQUAL_UINT32(60, addon_conn_every_wait_s(10000, 2000, 60));
    /* the edges of the manifest: 1 s and a day */
    TEST_ASSERT_EQUAL_UINT32(1, addon_conn_every_wait_s(0, 0, 1));
    TEST_ASSERT_EQUAL_UINT32(0, addon_conn_every_wait_s(0, 1000, 1));
    TEST_ASSERT_EQUAL_UINT32(86400, addon_conn_every_wait_s(0, 0, 86400));
}

void test_conn_lease_end(void)
{
    TEST_ASSERT_EQUAL_INT64(21000, addon_conn_lease_end_ms(1000, 20));
    TEST_ASSERT_EQUAL_INT64(61000, addon_conn_lease_end_ms(1000, 60));
    TEST_ASSERT_EQUAL_INT64(2000, addon_conn_lease_end_ms(1000, 1));
}

void test_conn_gate(void)
{
    char why[96];

    TEST_ASSERT_TRUE(addon_conn_gate(true, false, false, -1, 0, 60, why, sizeof(why)));
    TEST_ASSERT_TRUE(addon_conn_gate(true, false, false, 0, 60000, 60, why, sizeof(why)));

    /* the permission first, then a connection held, then the picker, then every_s */
    TEST_ASSERT_FALSE(addon_conn_gate(false, true, true, 0, 1000, 60, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("ble.connect needs the permission ble.connect", why);
    TEST_ASSERT_FALSE(addon_conn_gate(true, true, true, 0, 1000, 60, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("this add-on has a connection already", why);
    TEST_ASSERT_FALSE(addon_conn_gate(true, false, true, 0, 18000, 60, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("not now, the settings page is looking for "
                             "devices (at most 30 s)", why);
    TEST_ASSERT_FALSE(addon_conn_gate(true, false, false, 0, 18000, 60, why, sizeof(why)));
    TEST_ASSERT_EQUAL_STRING("the next connect is allowed in 42 s (every_s)", why);

    char line[192];

    (void)addon_conn_refused_text(line, sizeof(line), why);
    TEST_ASSERT_EQUAL_STRING(
        "ble.connect refused: the next connect is allowed in 42 s (every_s)", line);
    (void)addon_conn_notconn_text(line, sizeof(line), "read");
    TEST_ASSERT_EQUAL_STRING("ble.read: not connected", line);
    (void)addon_conn_call_refused_text(line, sizeof(line), "write",
                                       "too long to write without response");
    TEST_ASSERT_EQUAL_STRING("ble.write refused: too long to write without response", line);
}

/* ---- the words ---------------------------------------------------------------------- */

void test_conn_down_reason(void)
{
    /* our end */
    TEST_ASSERT_EQUAL_STRING("lease_over", addon_conn_down_reason(ADDON_CONN_END_LEASE, "", 0x16));
    TEST_ASSERT_EQUAL_STRING("closed", addon_conn_down_reason(ADDON_CONN_END_CLOSED, "", 0x16));
    /* the peer, and the supervision timeout */
    TEST_ASSERT_EQUAL_STRING("peer", addon_conn_down_reason(ADDON_CONN_END_NONE, "", 0x13));
    TEST_ASSERT_EQUAL_STRING("peer", addon_conn_down_reason(ADDON_CONN_END_NONE, "", 0x3E));
    TEST_ASSERT_EQUAL_STRING("peer", addon_conn_down_reason(ADDON_CONN_END_NONE, NULL, 0));
    TEST_ASSERT_EQUAL_STRING("timeout", addon_conn_down_reason(ADDON_CONN_END_NONE, "", 0x08));
    /* the causes of ble_manager win over what we asked */
    TEST_ASSERT_EQUAL_STRING("pairing_refused",
                             addon_conn_down_reason(ADDON_CONN_END_NONE, "pairing_refused", 0x05));
    TEST_ASSERT_EQUAL_STRING("bluetooth_off",
                             addon_conn_down_reason(ADDON_CONN_END_LEASE, "bluetooth_off", 0x16));
    TEST_ASSERT_EQUAL_STRING("pairing_refused",
                             addon_conn_down_reason(ADDON_CONN_END_CLOSED, "pairing_refused",
                                                    0x05));
    /* the device ended it first: its reason wins over our end, which was not the
       answer (2026-12-30) */
    TEST_ASSERT_EQUAL_STRING("peer", addon_conn_down_reason(ADDON_CONN_END_LEASE, "", 0x13));
    TEST_ASSERT_EQUAL_STRING("timeout", addon_conn_down_reason(ADDON_CONN_END_LEASE, "", 0x08));
    TEST_ASSERT_EQUAL_STRING("peer", addon_conn_down_reason(ADDON_CONN_END_CLOSED, "", 0x13));
    TEST_ASSERT_EQUAL_STRING("lease_over", addon_conn_down_reason(ADDON_CONN_END_LEASE, "", 0));
    /* a status word that is no cause does not change it */
    TEST_ASSERT_EQUAL_STRING("lease_over",
                             addon_conn_down_reason(ADDON_CONN_END_LEASE, "disconnected", 0x16));
}

void test_conn_fail_text(void)
{
    char t[48];

    addon_conn_fail_text("timeout", 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("timeout", t);
    addon_conn_fail_text("no_room", 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("no_room", t);
    addon_conn_fail_text("cancelled", 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("cancelled", t);
    addon_conn_fail_text("connect_failed", 0x3E, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("connect_failed (HCI 0x3e)", t);
    addon_conn_fail_text("connect_failed", 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("connect_failed", t);
    addon_conn_fail_text("", 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("failed", t);
    addon_conn_fail_text(NULL, 0, t, sizeof(t));
    TEST_ASSERT_EQUAL_STRING("failed", t);
}

/* ---- the event queue ------------------------------------------------------------------ */

static addon_cq_t q;

static addon_cev_t ev(uint8_t kind, uint8_t s, uint8_t c, uint32_t op)
{
    addon_cev_t e;

    memset(&e, 0, sizeof(e));
    e.kind = kind;
    e.op = op;
    memset(e.svc, s, 16);
    memset(e.chr, c, 16);
    return e;
}

void test_conn_value_cut(void)
{
    static addon_cev_t e;
    uint8_t big[600];

    memset(big, 0xAB, sizeof(big));
    addon_cev_set_data(&e, big, 0);
    TEST_ASSERT_EQUAL_UINT16(0, e.len);
    TEST_ASSERT_FALSE(e.cut);
    addon_cev_set_data(&e, big, 30);
    TEST_ASSERT_EQUAL_UINT16(30, e.len);
    TEST_ASSERT_EQUAL_UINT16(30, e.full_len);
    TEST_ASSERT_FALSE(e.cut);
    addon_cev_set_data(&e, big, 256);
    TEST_ASSERT_EQUAL_UINT16(256, e.len);
    TEST_ASSERT_FALSE(e.cut);
    addon_cev_set_data(&e, big, 257);
    TEST_ASSERT_EQUAL_UINT16(256, e.len);
    TEST_ASSERT_EQUAL_UINT16(257, e.full_len);
    TEST_ASSERT_TRUE(e.cut);
    addon_cev_set_data(&e, big, 512);
    TEST_ASSERT_EQUAL_UINT16(256, e.len);
    TEST_ASSERT_EQUAL_UINT16(512, e.full_len);
    TEST_ASSERT_EQUAL_HEX8(0xAB, e.data[255]);
}

void test_conn_queue_order_and_wrap(void)
{
    addon_cev_t e, o;

    addon_cq_reset(&q);
    TEST_ASSERT_FALSE(addon_cq_pending(&q));
    TEST_ASSERT_FALSE(addon_cq_take(&q, &o));

    /* in order, across the wrap of the ring, many times over */
    for (uint32_t round = 0; round < 5; round++)
    {
        for (uint32_t k = 0; k < 6; k++)
        {
            e = ev(ADDON_CEV_READ, 1, 1, round * 10 + k);
            TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
        }

        for (uint32_t k = 0; k < 6; k++)
        {
            TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
            TEST_ASSERT_EQUAL_UINT32(round * 10 + k, o.op);
        }

        TEST_ASSERT_FALSE(addon_cq_pending(&q));
    }

    TEST_ASSERT_EQUAL_UINT32(0, q.dropped);
}

void test_conn_queue_notify_replace(void)
{
    addon_cev_t e, o;

    addon_cq_reset(&q);
    e = ev(ADDON_CEV_NOTIFY, 1, 1, 0);
    e.data[0] = 1;
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    e = ev(ADDON_CEV_NOTIFY, 1, 2, 0);              /* another characteristic */
    e.data[0] = 2;
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    e = ev(ADDON_CEV_READ, 1, 1, 7);                /* a READ of the same one: never replaced */
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    e = ev(ADDON_CEV_NOTIFY, 1, 1, 0);              /* the latest of the first wins */
    e.data[0] = 3;
    TEST_ASSERT_EQUAL(ADDON_CQ_REPLACED, addon_cq_put(&q, &e));
    TEST_ASSERT_EQUAL_UINT32(1, q.dropped);
    TEST_ASSERT_EQUAL(3, q.count);

    /* in the old one's place: first out, with the new value */
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL(ADDON_CEV_NOTIFY, o.kind);
    TEST_ASSERT_EQUAL_UINT8(3, o.data[0]);
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL_UINT8(2, o.data[0]);
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL(ADDON_CEV_READ, o.kind);

    /* a taken one is not replaced any more */
    e = ev(ADDON_CEV_NOTIFY, 1, 1, 0);
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    TEST_ASSERT_EQUAL_UINT32(1, q.dropped);
}

void test_conn_queue_make_room_and_full(void)
{
    addon_cev_t e, o;

    /* 7 values and 1 NOTIFY: a ninth makes room by dropping the NOTIFY */
    addon_cq_reset(&q);

    for (uint32_t k = 0; k < 4; k++)
    {
        e = ev(ADDON_CEV_READ, 1, 1, k);
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    }

    e = ev(ADDON_CEV_NOTIFY, 1, 1, 0);
    TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));

    for (uint32_t k = 4; k < 7; k++)
    {
        e = ev(ADDON_CEV_WRITTEN, 1, 1, k);
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    }

    TEST_ASSERT_EQUAL(ADDON_CONN_Q, q.count);
    e = ev(ADDON_CEV_DOWN, 0, 0, 0);
    TEST_ASSERT_EQUAL(ADDON_CQ_MADE_ROOM, addon_cq_put(&q, &e));
    TEST_ASSERT_EQUAL_UINT32(1, q.dropped);
    TEST_ASSERT_EQUAL(ADDON_CONN_Q, q.count);

    /* the order of the others is kept, the new one is last */
    for (uint32_t k = 0; k < 7; k++)
    {
        TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
        TEST_ASSERT_EQUAL_UINT32(k, o.op);
        TEST_ASSERT_NOT_EQUAL(ADDON_CEV_NOTIFY, o.kind);
    }

    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL(ADDON_CEV_DOWN, o.kind);

    /* the oldest of several NOTIFYs goes, one at a time */
    addon_cq_reset(&q);

    for (uint8_t k = 0; k < ADDON_CONN_Q; k++)
    {
        e = ev(ADDON_CEV_NOTIFY, 1, (uint8_t)(k + 1), 0);
        e.data[0] = k;
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    }

    e = ev(ADDON_CEV_NOTIFY, 1, 99, 0);
    e.data[0] = 99;
    TEST_ASSERT_EQUAL(ADDON_CQ_MADE_ROOM, addon_cq_put(&q, &e));
    TEST_ASSERT_TRUE(addon_cq_take(&q, &o));
    TEST_ASSERT_EQUAL_UINT8(1, o.data[0]);          /* 0 was dropped */

    /* all values, none to drop: the link must end */
    addon_cq_reset(&q);

    for (uint32_t k = 0; k < ADDON_CONN_Q; k++)
    {
        e = ev(ADDON_CEV_READ, 1, 1, k);
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &e));
    }

    e = ev(ADDON_CEV_NOTIFY, 1, 1, 0);
    TEST_ASSERT_EQUAL(ADDON_CQ_FULL, addon_cq_put(&q, &e));
    e = ev(ADDON_CEV_DOWN, 0, 0, 0);
    TEST_ASSERT_EQUAL(ADDON_CQ_FULL, addon_cq_put(&q, &e));
    TEST_ASSERT_EQUAL(ADDON_CONN_Q, q.count);
    TEST_ASSERT_EQUAL_UINT32(0, q.dropped);
}

/* ---- the requests, subscriptions and hints --------------------------------------------- */

void test_conn_ops_table(void)
{
    static addon_cops_t t;
    uint8_t s[16] = { 1 }, c[16] = { 2 };
    addon_cop_t o;

    addon_cops_clear(&t);
    TEST_ASSERT_EQUAL(0, addon_cops_count(&t));
    TEST_ASSERT_FALSE(addon_cops_take(&t, 5, &o));

    for (uint32_t k = 1; k <= ADDON_CONN_OPS; k++)
    {
        TEST_ASSERT_TRUE(addon_cops_add(&t, ADDON_COP_READ, k, (k % 2) != 0, s, c));
    }

    TEST_ASSERT_FALSE(addon_cops_add(&t, ADDON_COP_READ, 99, true, s, c));   /* full */
    TEST_ASSERT_EQUAL(ADDON_CONN_OPS, addon_cops_count(&t));

    TEST_ASSERT_TRUE(addon_cops_take(&t, 3, &o));
    TEST_ASSERT_EQUAL_UINT32(3, o.op);
    TEST_ASSERT_TRUE(o.has_fn);
    TEST_ASSERT_EQUAL_UINT8(1, o.svc[0]);
    TEST_ASSERT_FALSE(addon_cops_take(&t, 3, &o));           /* once */
    TEST_ASSERT_TRUE(addon_cops_add(&t, ADDON_COP_WRITE, 99, false, s, c));  /* its place */

    size_t left = 0;

    while (addon_cops_take_any(&t, &o))
    {
        left++;
    }

    TEST_ASSERT_EQUAL(ADDON_CONN_OPS, left);
    TEST_ASSERT_EQUAL(0, addon_cops_count(&t));
}

void test_conn_subscriptions(void)
{
    static addon_csubs_t t;
    uint8_t s[16] = { 0 }, c[16] = { 0 };
    bool existed;

    addon_csubs_clear(&t);

    for (uint8_t k = 0; k < ADDON_CONN_SUBS; k++)
    {
        c[0] = k;
        TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed));
        TEST_ASSERT_FALSE(existed);
    }

    c[0] = 200;
    TEST_ASSERT_FALSE(addon_csubs_add(&t, s, c, false, &existed));  /* the ninth */
    TEST_ASSERT_FALSE(existed);
    c[0] = 3;
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed));   /* again: no new place */
    TEST_ASSERT_TRUE(existed);
    TEST_ASSERT_TRUE(addon_csubs_has(&t, s, c));
    TEST_ASSERT_TRUE(addon_csubs_remove(&t, s, c));
    TEST_ASSERT_FALSE(addon_csubs_has(&t, s, c));
    TEST_ASSERT_FALSE(addon_csubs_remove(&t, s, c));
    c[0] = 200;
    TEST_ASSERT_TRUE(addon_csubs_add(&t, s, c, false, &existed));   /* the freed place */
    s[5] = 1;                                                /* another service, same chr */
    TEST_ASSERT_FALSE(addon_csubs_has(&t, s, c));
}

void test_conn_type_hints(void)
{
    static addon_chints_t h;
    uint8_t a[6] = { 1, 2, 3, 4, 5, 6 };
    uint8_t t = 9;

    addon_chints_clear(&h);
    TEST_ASSERT_FALSE(addon_chints_get(&h, a, &t));
    addon_chints_put(&h, a, 1);
    TEST_ASSERT_TRUE(addon_chints_get(&h, a, &t));
    TEST_ASSERT_EQUAL_UINT8(1, t);
    addon_chints_put(&h, a, 0);                      /* the latest report's */
    TEST_ASSERT_TRUE(addon_chints_get(&h, a, &t));
    TEST_ASSERT_EQUAL_UINT8(0, t);

    /* more addresses than places: the oldest is forgotten, the rest stay */
    for (uint8_t k = 1; k <= ADDON_CONN_HINTS; k++)
    {
        uint8_t b[6] = { 9, 9, 9, 9, 9, k };

        addon_chints_put(&h, b, 1);
    }

    TEST_ASSERT_FALSE(addon_chints_get(&h, a, &t));  /* the first one went */
    uint8_t last[6] = { 9, 9, 9, 9, 9, ADDON_CONN_HINTS };

    TEST_ASSERT_TRUE(addon_chints_get(&h, last, &t));
    uint8_t second[6] = { 9, 9, 9, 9, 9, 1 };

    TEST_ASSERT_TRUE(addon_chints_get(&h, second, &t));
}

/* ---- options ----------------------------------------------------------------------------- */

void test_conn_options(void)
{
    uint8_t a[6] = { 0 };
    uint8_t ty = 9;

    TEST_ASSERT_TRUE(addon_conn_addr_parse("aa:bb:cc:dd:ee:ff", a, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xAA, a[0]);
    TEST_ASSERT_EQUAL_HEX8(0xFF, a[5]);
    TEST_ASSERT_TRUE(addon_conn_addr_parse("01:23:45:67:89:AB", a, NULL));
    TEST_ASSERT_EQUAL_HEX8(0xAB, a[5]);

    static const char *const BAD[] =
    {
        "", "aa:bb:cc:dd:ee", "aa:bb:cc:dd:ee:ff:00", "aa-bb-cc-dd-ee-ff",
        "aabbccddeeff", "aa:bb:cc:dd:ee:fg", "aa:bb:cc:dd:ee:f", " a:bb:cc:dd:ee:ff",
        "aa:bb:cc:dd:ee:ff ",
    };

    a[0] = 0x42;

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(addon_conn_addr_parse(BAD[i], a, NULL), BAD[i]);
    }

    TEST_ASSERT_FALSE(addon_conn_addr_parse(NULL, a, NULL));
    TEST_ASSERT_EQUAL_HEX8(0x42, a[0]);               /* a refused one changes nothing */

    TEST_ASSERT_TRUE(addon_conn_atype_parse("public", &ty));
    TEST_ASSERT_EQUAL_UINT8(0, ty);
    TEST_ASSERT_TRUE(addon_conn_atype_parse("random", &ty));
    TEST_ASSERT_EQUAL_UINT8(1, ty);
    TEST_ASSERT_FALSE(addon_conn_atype_parse("Public", &ty));
    TEST_ASSERT_FALSE(addon_conn_atype_parse("", &ty));
    TEST_ASSERT_FALSE(addon_conn_atype_parse(NULL, &ty));

    TEST_ASSERT_TRUE(addon_conn_timeout_ok(1000, err, sizeof(err)));
    TEST_ASSERT_TRUE(addon_conn_timeout_ok(5000, err, sizeof(err)));
    TEST_ASSERT_TRUE(addon_conn_timeout_ok(10000, err, sizeof(err)));
    TEST_ASSERT_FALSE(addon_conn_timeout_ok(999, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("ble.connect: timeout_ms must be 1000..10000", err);
    TEST_ASSERT_FALSE(addon_conn_timeout_ok(10001, err, sizeof(err)));
    TEST_ASSERT_FALSE(addon_conn_timeout_ok(-1, err, sizeof(err)));

    char m[96];

    addon_conn_msg_addr(m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("ble.connect: the address must be like aa:bb:cc:dd:ee:ff", m);
    addon_conn_msg_atype(m, sizeof(m));
    TEST_ASSERT_EQUAL_STRING("ble.connect: addr_type must be \"public\" or \"random\"", m);
    addon_conn_msg_uuid(m, sizeof(m), "read");
    TEST_ASSERT_EQUAL_STRING("ble.read: a service or characteristic is not a UUID", m);
    addon_conn_msg_opt_type(m, sizeof(m), "write", "response", ADDON_BO_BOOL);
    TEST_ASSERT_EQUAL_STRING("ble.write: response must be true or false", m);
    addon_conn_msg_opt_type(m, sizeof(m), "connect", "timeout_ms", ADDON_BO_INT);
    TEST_ASSERT_EQUAL_STRING("ble.connect: timeout_ms must be an integer", m);
}

void test_conn_keys(void)
{
    char k[ADDON_CONN_KEY_MAX];
    uint8_t s[16], c[16];

    addon_conn_op_key(k, sizeof(k), 42);
    TEST_ASSERT_EQUAL_STRING("op:42", k);

    for (int i = 0; i < 16; i++)
    {
        s[i] = (uint8_t)i;
        c[i] = (uint8_t)(0xF0 + i);
    }

    addon_conn_sub_key(k, sizeof(k), s, c);
    TEST_ASSERT_EQUAL_STRING("sub:000102030405060708090a0b0c0d0e0f"
                             "f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", k);
    TEST_ASSERT_TRUE(strlen(k) < ADDON_CONN_KEY_MAX);
    addon_conn_sub_key(k, 10, s, c);                 /* too small a buffer: empty */
    TEST_ASSERT_EQUAL_STRING("", k);
}
