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
 * @file test_ble_disc.c
 * @brief ble.services (2026-12-31): the words of the GATT properties, the
 *        grouping of a discovery's flat entries, the UUID text the add-on is
 *        shown (and can pass back), the one-discovery-at-a-time table, the
 *        refusal sentences, and the event queue's rules for the new event.
 */
#include <string.h>

#include "unity.h"

#include "addon_ble_conn.h"

static addon_disc_entry_t ent(uint8_t kind, uint8_t props, uint8_t first, uint16_t handle)
{
    addon_disc_entry_t e;

    memset(&e, 0, sizeof(e));
    e.kind = kind;
    e.props = props;
    e.uuid[0] = first;
    e.handle = handle;
    return e;
}

void test_disc_props_every_bit(void)
{
    static const char *const W[8] = { "broadcast", "read", "write_no_response", "write",
                                      "notify", "indicate", "signed_write", "extended" };
    const char *out[8];

    for (unsigned b = 0; b < 8; b++)
    {
        TEST_ASSERT_EQUAL(1, addon_disc_props_words((uint8_t)(1u << b), out));
        TEST_ASSERT_EQUAL_STRING(W[b], out[0]);
    }
}

void test_disc_props_order_and_bounds(void)
{
    const char *out[8];

    TEST_ASSERT_EQUAL(0, addon_disc_props_words(0, out));
    TEST_ASSERT_EQUAL(8, addon_disc_props_words(0xff, out));

    for (unsigned b = 0; b < 8; b++)
    {
        TEST_ASSERT_NOT_NULL(out[b]);
    }

    TEST_ASSERT_EQUAL_STRING("broadcast", out[0]);
    TEST_ASSERT_EQUAL_STRING("extended", out[7]);

    /* read + notify, in the order of the bits, not of the call */
    TEST_ASSERT_EQUAL(2, addon_disc_props_words(0x12, out));
    TEST_ASSERT_EQUAL_STRING("read", out[0]);
    TEST_ASSERT_EQUAL_STRING("notify", out[1]);

    /* write, write_no_response and read: a typical UART characteristic */
    TEST_ASSERT_EQUAL(3, addon_disc_props_words(0x0e, out));
    TEST_ASSERT_EQUAL_STRING("read", out[0]);
    TEST_ASSERT_EQUAL_STRING("write_no_response", out[1]);
    TEST_ASSERT_EQUAL_STRING("write", out[2]);
}

void test_disc_group_services_and_characteristics(void)
{
    addon_disc_entry_t e[] =
    {
        ent(ADDON_DISC_SVC, 0, 1, 1), ent(ADDON_DISC_CHR, 2, 2, 3), ent(ADDON_DISC_CHR, 0x10, 3, 5),
        ent(ADDON_DISC_SVC, 0, 4, 9), ent(ADDON_DISC_CHR, 8, 5, 11),
    };
    addon_disc_group_t g;
    size_t pos = 0;

    TEST_ASSERT_TRUE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_TRUE(g.svc == &e[0]);
    TEST_ASSERT_TRUE(g.chr == &e[1]);
    TEST_ASSERT_EQUAL(2, g.nchr);
    TEST_ASSERT_EQUAL(3, pos);

    TEST_ASSERT_TRUE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_TRUE(g.svc == &e[3]);
    TEST_ASSERT_TRUE(g.chr == &e[4]);
    TEST_ASSERT_EQUAL(1, g.nchr);
    TEST_ASSERT_EQUAL(5, pos);

    TEST_ASSERT_FALSE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_EQUAL(5, pos);
    TEST_ASSERT_FALSE(addon_disc_next(e, 5, &pos, &g));     /* and stays so */
}

void test_disc_group_edges(void)
{
    addon_disc_entry_t e[] =
    {
        ent(ADDON_DISC_CHR, 2, 9, 1),                       /* before any service: skipped */
        ent(ADDON_DISC_SVC, 0, 1, 2), ent(ADDON_DISC_SVC, 0, 2, 3),     /* a service with none */
        ent(ADDON_DISC_CHR, 2, 3, 4),
        ent(ADDON_DISC_SVC, 0, 4, 5),                       /* the last, with none */
    };
    addon_disc_group_t g;
    size_t pos = 0;

    TEST_ASSERT_TRUE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_TRUE(g.svc == &e[1]);
    TEST_ASSERT_NULL(g.chr);
    TEST_ASSERT_EQUAL(0, g.nchr);
    TEST_ASSERT_TRUE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_TRUE(g.svc == &e[2]);
    TEST_ASSERT_TRUE(g.chr == &e[3]);
    TEST_ASSERT_EQUAL(1, g.nchr);
    TEST_ASSERT_TRUE(addon_disc_next(e, 5, &pos, &g));
    TEST_ASSERT_TRUE(g.svc == &e[4]);
    TEST_ASSERT_EQUAL(0, g.nchr);
    TEST_ASSERT_FALSE(addon_disc_next(e, 5, &pos, &g));

    /* nothing, and only characteristics: no service */
    pos = 0;
    TEST_ASSERT_FALSE(addon_disc_next(e, 0, &pos, &g));
    pos = 0;
    TEST_ASSERT_FALSE(addon_disc_next(e, 1, &pos, &g));
    TEST_ASSERT_EQUAL(1, pos);
}

void test_disc_group_full_buffer(void)
{
    static addon_disc_buf_t b;
    addon_disc_group_t g;
    size_t pos = 0;
    size_t svcs = 0;
    size_t chrs = 0;

    for (size_t i = 0; i < ADDON_DISC_MAX; i++)
    {
        b.e[i] = ent((i % 5 == 0) ? ADDON_DISC_SVC : ADDON_DISC_CHR, 2, (uint8_t)i, (uint16_t)i);
    }

    while (addon_disc_next(b.e, ADDON_DISC_MAX, &pos, &g))
    {
        svcs++;
        chrs += g.nchr;
    }

    TEST_ASSERT_EQUAL(26, svcs);                /* 0, 5, ..., 125 */
    TEST_ASSERT_EQUAL(102, chrs);
    TEST_ASSERT_EQUAL(ADDON_DISC_MAX, pos);
    TEST_ASSERT_EQUAL(128, ADDON_DISC_MAX);
}

/* the buffer's size is what the README says it costs */
void test_disc_buffer_size(void)
{
    TEST_ASSERT_EQUAL(20, sizeof(addon_disc_entry_t));
    TEST_ASSERT_EQUAL(2560, sizeof(addon_disc_buf_t));
}

/* the text an add-on is shown for a UUID is the text it can pass back */
void test_disc_uuid_text_round_trip(void)
{
    char text[ADDON_UUID_TEXT_MAX];
    addon_uuid_t u;
    addon_uuid_t back;

    /* 0x180F on the Bluetooth base, air order */
    static const uint8_t SHORT[16] = { 0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
                                       0x00, 0x10, 0x00, 0x00, 0x0f, 0x18, 0x00, 0x00 };
    /* 6e400001-b5a3-f393-e0a9-e50e24dcca9e (the Nordic UART service), air order */
    static const uint8_t LONG[16] = { 0x9e, 0xca, 0xdc, 0x24, 0x0e, 0xe5, 0xa9, 0xe0,
                                      0x93, 0xf3, 0xa3, 0xb5, 0x01, 0x00, 0x40, 0x6e };
    /* 0x0000FFE0 is a 16 bit one; 0x12345678 is a 32 bit one */
    static const uint8_t WIDE[16] = { 0xfb, 0x34, 0x9b, 0x5f, 0x80, 0x00, 0x00, 0x80,
                                      0x00, 0x10, 0x00, 0x00, 0x78, 0x56, 0x34, 0x12 };

    memcpy(u.b, SHORT, 16);
    addon_uuid_format(&u, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("180F", text);
    TEST_ASSERT_TRUE(addon_uuid_parse(text, &back));
    TEST_ASSERT_EQUAL_MEMORY(SHORT, back.b, 16);

    memcpy(u.b, LONG, 16);
    addon_uuid_format(&u, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("6e400001-b5a3-f393-e0a9-e50e24dcca9e", text);
    TEST_ASSERT_TRUE(addon_uuid_parse(text, &back));
    TEST_ASSERT_EQUAL_MEMORY(LONG, back.b, 16);

    memcpy(u.b, WIDE, 16);
    addon_uuid_format(&u, text, sizeof(text));
    TEST_ASSERT_EQUAL_STRING("12345678", text);
    TEST_ASSERT_TRUE(addon_uuid_parse(text, &back));
    TEST_ASSERT_EQUAL_MEMORY(WIDE, back.b, 16);
}

void test_disc_one_at_a_time_table(void)
{
    addon_cops_t t;
    static const uint8_t Z[16];

    addon_cops_clear(&t);
    TEST_ASSERT_FALSE(addon_cops_has_kind(&t, ADDON_COP_DISC));
    TEST_ASSERT_TRUE(addon_cops_add(&t, ADDON_COP_READ, 1, true, Z, Z));
    TEST_ASSERT_FALSE(addon_cops_has_kind(&t, ADDON_COP_DISC));     /* a read is no discovery */
    TEST_ASSERT_TRUE(addon_cops_add(&t, ADDON_COP_DISC, 2, true, Z, Z));
    TEST_ASSERT_TRUE(addon_cops_has_kind(&t, ADDON_COP_DISC));
    TEST_ASSERT_TRUE(addon_cops_has_kind(&t, ADDON_COP_READ));

    /* the kind is looked at without taking (2026-12-31) */
    TEST_ASSERT_TRUE(addon_cops_peek_kind(&t, 2, ADDON_COP_DISC));
    TEST_ASSERT_FALSE(addon_cops_peek_kind(&t, 2, ADDON_COP_READ));
    TEST_ASSERT_FALSE(addon_cops_peek_kind(&t, 99, ADDON_COP_DISC));
    TEST_ASSERT_TRUE(addon_cops_has_kind(&t, ADDON_COP_DISC));      /* still there */

    addon_cop_t op;

    TEST_ASSERT_TRUE(addon_cops_take(&t, 2, &op));
    TEST_ASSERT_EQUAL(ADDON_COP_DISC, op.kind);
    TEST_ASSERT_FALSE(addon_cops_has_kind(&t, ADDON_COP_DISC));     /* the next may begin */
    TEST_ASSERT_TRUE(addon_cops_add(&t, ADDON_COP_DISC, 3, true, Z, Z));

    /* a link that ended answers it with the oldest-first sweep */
    TEST_ASSERT_TRUE(addon_cops_take_any(&t, &op));
    TEST_ASSERT_EQUAL(ADDON_COP_READ, op.kind);
    TEST_ASSERT_TRUE(addon_cops_take_any(&t, &op));
    TEST_ASSERT_EQUAL(ADDON_COP_DISC, op.kind);
    TEST_ASSERT_FALSE(addon_cops_has_kind(&t, ADDON_COP_DISC));
}

void test_disc_refusal_sentences(void)
{
    char out[ADDON_WARN_LINE];

    TEST_ASSERT_EQUAL_STRING("a discovery is running already", ADDON_CONN_DISC_BUSY);
    (void)addon_conn_call_refused_text(out, sizeof(out), "services", ADDON_CONN_DISC_BUSY);
    TEST_ASSERT_EQUAL_STRING("ble.services refused: a discovery is running already", out);
    (void)addon_conn_notconn_text(out, sizeof(out), "services");
    TEST_ASSERT_EQUAL_STRING("ble.services: not connected", out);
    (void)addon_conn_call_refused_text(out, sizeof(out), "services",
                                       "no memory for the discovery");
    TEST_ASSERT_EQUAL_STRING("ble.services refused: no memory for the discovery", out);
    addon_conn_op_key(out, sizeof(out), 7);
    TEST_ASSERT_EQUAL_STRING("op:7", out);
}

/* a DISCOVERED event is an answer: never replaced, and room is made for it
   by dropping the oldest notification */
void test_disc_event_queue_rules(void)
{
    static addon_cq_t q;
    addon_cev_t ev;

    addon_cq_reset(&q);
    memset(&ev, 0, sizeof(ev));

    for (int i = 0; i < ADDON_CONN_Q; i++)
    {
        ev.kind = ADDON_CEV_NOTIFY;
        ev.chr[0] = (uint8_t)i;
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &ev));
    }

    ev.kind = ADDON_CEV_DISCOVERED;
    ev.op = 5;
    ev.len = 40;
    ev.cut = true;
    TEST_ASSERT_EQUAL(ADDON_CQ_MADE_ROOM, addon_cq_put(&q, &ev));

    /* a second one (another request, later) is a place of its own */
    ev.op = 6;
    TEST_ASSERT_EQUAL(ADDON_CQ_MADE_ROOM, addon_cq_put(&q, &ev));

    addon_cev_t out;
    int seen = 0;

    while (addon_cq_take(&q, &out))
    {
        if (out.kind == ADDON_CEV_DISCOVERED)
        {
            TEST_ASSERT_EQUAL(5 + seen, out.op);
            TEST_ASSERT_EQUAL(40, out.len);
            TEST_ASSERT_TRUE(out.cut);
            seen++;
        }
    }

    TEST_ASSERT_EQUAL(2, seen);

    /* with nothing to drop and no place, the link must end, as for any answer */
    addon_cq_reset(&q);
    ev.kind = ADDON_CEV_DISCOVERED;

    for (int i = 0; i < ADDON_CONN_Q; i++)
    {
        TEST_ASSERT_EQUAL(ADDON_CQ_PUT, addon_cq_put(&q, &ev));
    }

    TEST_ASSERT_EQUAL(ADDON_CQ_FULL, addon_cq_put(&q, &ev));
}
