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
 * @file test_wire.c
 * @brief The protobuf wire format: varints at their edges, each wire type,
 *        what is refused, the writers read back, and a fuzz of the reader
 *        (every vector cut at every length and read at every offset, 400
 *        mutations of each, random bytes; fixed-seed xorshift), checking
 *        every field it gives stays inside the range it was asked to read.
 */
#include <string.h>

#include "unity.h"

#include "addon_lib.h"

static addon_wire_field_t f[ADDON_WIRE_FIELDS_MAX];
static size_t n;

static bool read_all(const uint8_t *b, size_t len)
{
    return addon_wire_fields(b, len, 0, len, f, ADDON_WIRE_FIELDS_MAX, &n);
}

void test_wire_varint(void)
{
    static const struct { uint8_t b[11]; size_t len; uint64_t v; } OK[] =
    {
        { { 0x00 }, 1, 0 },
        { { 0x01 }, 1, 1 },
        { { 0x7F }, 1, 127 },
        { { 0x80, 0x01 }, 2, 128 },
        { { 0xAC, 0x02 }, 2, 300 },
        { { 0xFF, 0xFF, 0xFF, 0xFF, 0x0F }, 5, 0xFFFFFFFFu },
        { { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0x01 }, 10,
          UINT64_MAX },
        { { 0x80, 0x80, 0x00 }, 3, 0 },                   /* padded, still one */
    };

    for (size_t i = 0; i < sizeof(OK) / sizeof(OK[0]); i++)
    {
        size_t off = 0;
        uint64_t v = 7;

        TEST_ASSERT_TRUE(addon_wire_varint(OK[i].b, OK[i].len, &off, &v));
        TEST_ASSERT_EQUAL_UINT64(OK[i].v, v);
        TEST_ASSERT_EQUAL(OK[i].len, off);

        /* cut anywhere before its end: refused, nothing moved */
        for (size_t cut = 0; cut < OK[i].len; cut++)
        {
            off = 0;
            TEST_ASSERT_FALSE(addon_wire_varint(OK[i].b, cut, &off, &v));
            TEST_ASSERT_EQUAL(0, off);
        }
    }

    /* past 64 bits, longer than 10 bytes */
    static const uint8_t BIG[] = { 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF, 0xFF,
                                   0x02 };
    static const uint8_t LONG[] = { 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80, 0x80,
                                    0x80, 0x80, 0x00 };
    size_t off = 0;
    uint64_t v;

    TEST_ASSERT_FALSE(addon_wire_varint(BIG, sizeof(BIG), &off, &v));
    TEST_ASSERT_FALSE(addon_wire_varint(LONG, sizeof(LONG), &off, &v));
    TEST_ASSERT_EQUAL(0, off);

    /* the writer, read back */
    static const uint64_t VALS[] = { 0, 1, 127, 128, 300, 16383, 16384, 0xFFFFFFFFu,
                                     (uint64_t)-1 };

    for (size_t i = 0; i < sizeof(VALS) / sizeof(VALS[0]); i++)
    {
        uint8_t b[ADDON_WIRE_VARINT_MAX];
        size_t len = addon_wire_put_varint(b, VALS[i]);

        off = 0;
        TEST_ASSERT_TRUE(addon_wire_varint(b, len, &off, &v));
        TEST_ASSERT_EQUAL_UINT64(VALS[i], v);
        TEST_ASSERT_EQUAL(len, off);
    }

    uint8_t b[ADDON_WIRE_VARINT_MAX];

    TEST_ASSERT_EQUAL(10, addon_wire_put_varint(b, (uint64_t)-1)); /* int32 -1 too */
    TEST_ASSERT_EQUAL(1, addon_wire_put_tag(b, 1, ADDON_WT_VARINT));
    TEST_ASSERT_EQUAL_HEX8(0x08, b[0]);
    TEST_ASSERT_EQUAL(2, addon_wire_put_tag(b, 16, ADDON_WT_LEN));
    TEST_ASSERT_EQUAL_HEX8(0x82, b[0]);
    TEST_ASSERT_EQUAL_HEX8(0x01, b[1]);
    TEST_ASSERT_EQUAL(0, addon_wire_put_tag(b, 0, ADDON_WT_VARINT));
    TEST_ASSERT_EQUAL(0, addon_wire_put_tag(b, 1u << 29, ADDON_WT_VARINT));
    TEST_ASSERT_EQUAL(0, addon_wire_put_tag(b, 1, 3));
    TEST_ASSERT_EQUAL(0, addon_wire_put_tag(b, 1, 6));
}

void test_wire_fields(void)
{
    /* field 1 varint 150, field 2 "testing", field 3 fixed32, field 4
       fixed64, field 536870911 varint 0 */
    static const uint8_t MSG[] =
    {
        0x08, 0x96, 0x01,
        0x12, 0x07, 't', 'e', 's', 't', 'i', 'n', 'g',
        0x1D, 0x78, 0x56, 0x34, 0x12,
        0x21, 1, 2, 3, 4, 5, 6, 7, 8,
        0xF8, 0xFF, 0xFF, 0xFF, 0x0F, 0x00,
    };

    TEST_ASSERT_TRUE(read_all(MSG, sizeof(MSG)));
    TEST_ASSERT_EQUAL(5, n);
    TEST_ASSERT_EQUAL(1, f[0].field);
    TEST_ASSERT_EQUAL(ADDON_WT_VARINT, f[0].wt);
    TEST_ASSERT_EQUAL_UINT64(150, f[0].value);
    TEST_ASSERT_EQUAL(2, f[1].field);
    TEST_ASSERT_EQUAL(ADDON_WT_LEN, f[1].wt);
    TEST_ASSERT_EQUAL(5, f[1].off);
    TEST_ASSERT_EQUAL(7, f[1].len);
    TEST_ASSERT_EQUAL_MEMORY("testing", MSG + f[1].off, 7);
    TEST_ASSERT_EQUAL_UINT64(0x12345678u, f[2].value);
    TEST_ASSERT_EQUAL(ADDON_WT_FIXED64, f[3].wt);
    TEST_ASSERT_EQUAL_UINT64(0x0807060504030201ull, f[3].value);
    TEST_ASSERT_EQUAL(536870911u, f[4].field);

    /* a nested message read by calling again on the LEN field's range */
    static const uint8_t NEST[] = { 0x0A, 0x04, 0x08, 0x2A, 0x10, 0x05 };

    TEST_ASSERT_TRUE(read_all(NEST, sizeof(NEST)));
    TEST_ASSERT_EQUAL(1, n);
    TEST_ASSERT_TRUE(addon_wire_fields(NEST, sizeof(NEST), f[0].off, f[0].len, f,
                                       ADDON_WIRE_FIELDS_MAX, &n));
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL_UINT64(42, f[0].value);
    TEST_ASSERT_EQUAL_UINT64(5, f[1].value);

    /* empty: no field */
    TEST_ASSERT_TRUE(addon_wire_fields(MSG, sizeof(MSG), 3, 0, f, 4, &n));
    TEST_ASSERT_EQUAL(0, n);

    /* refused: groups, wire types 6 and 7, field 0, past 2^29 - 1, a
       length past the end, a fixed32 cut short, a range outside the bytes,
       too many fields */
    static const struct { uint8_t b[8]; size_t len; } BAD[] =
    {
        { { 0x0B, 0x0C }, 2 },                      /* group start, end   */
        { { 0x0C }, 1 },
        { { 0x0E, 0x00 }, 2 },
        { { 0x0F, 0x00 }, 2 },
        { { 0x00, 0x00 }, 2 },                      /* field 0            */
        { { 0x80, 0x80, 0x80, 0x80, 0x10, 0x00 }, 6 }, /* field 2^29     */
        { { 0x0A, 0x05, 1, 2 }, 4 },                /* LEN past the end   */
        { { 0x0A, 0xFF, 0xFF, 0xFF, 0xFF, 0x0F }, 6 }, /* a huge LEN     */
        { { 0x0D, 1, 2, 3 }, 4 },                   /* fixed32 cut        */
        { { 0x09, 1, 2, 3, 4, 5, 6, 7 }, 8 },       /* fixed64 cut        */
        { { 0x08 }, 1 },                            /* varint missing     */
        { { 0x08, 0x80 }, 2 },                      /* varint cut         */
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(read_all(BAD[i].b, BAD[i].len), "bad vector");
    }

    TEST_ASSERT_FALSE(addon_wire_fields(MSG, sizeof(MSG), sizeof(MSG) + 1, 0, f, 4,
                                        &n));
    TEST_ASSERT_FALSE(addon_wire_fields(MSG, sizeof(MSG), 3, sizeof(MSG), f, 4, &n));
    TEST_ASSERT_FALSE(addon_wire_fields(MSG, sizeof(MSG), 0, sizeof(MSG), f, 4, &n));
    TEST_ASSERT_FALSE(addon_wire_fields(NULL, 0, 0, 0, f, 4, &n));

    static uint8_t many[2 * (ADDON_WIRE_FIELDS_MAX + 1)];

    for (size_t i = 0; i < sizeof(many); i += 2)
    {
        many[i] = 0x08;
        many[i + 1] = (uint8_t)i & 0x7F;
    }

    TEST_ASSERT_TRUE(read_all(many, 2 * ADDON_WIRE_FIELDS_MAX));
    TEST_ASSERT_EQUAL(ADDON_WIRE_FIELDS_MAX, n);
    TEST_ASSERT_FALSE(read_all(many, sizeof(many)));
}

/* ---- the fuzz ---------------------------------------------------------- */

static uint32_t s_rng = 0x2545F491u;

static uint32_t rnd(void)
{
    s_rng ^= s_rng << 13;
    s_rng ^= s_rng >> 17;
    s_rng ^= s_rng << 5;
    return s_rng;
}

/* the reader on b[off, off+len): whatever it says, every field it gives
   lies inside that range, and the same call gives the same answer */
static void check(const uint8_t *b, size_t size, size_t off, size_t len)
{
    addon_wire_field_t a[ADDON_WIRE_FIELDS_MAX];  /* one a level: nested */
    addon_wire_field_t g[ADDON_WIRE_FIELDS_MAX];
    size_t m = 0;
    size_t m2 = 0;
    bool ok = addon_wire_fields(b, size, off, len, a, ADDON_WIRE_FIELDS_MAX, &m);
    bool ok2 = addon_wire_fields(b, size, off, len, g, ADDON_WIRE_FIELDS_MAX, &m2);

    TEST_ASSERT_EQUAL(ok, ok2);
    TEST_ASSERT_EQUAL(m, m2);
    TEST_ASSERT_TRUE(m <= ADDON_WIRE_FIELDS_MAX);
    if (m > 0)
    {
        TEST_ASSERT_EQUAL_MEMORY(a, g, m * sizeof(a[0]));
    }

    if (!ok)
    {
        return;
    }

    TEST_ASSERT_TRUE(off <= size && len <= size - off);

    for (size_t i = 0; i < m; i++)
    {
        TEST_ASSERT_TRUE(a[i].field >= 1 && a[i].field < (1u << 29));
        TEST_ASSERT_TRUE(a[i].wt == 0 || a[i].wt == 1 || a[i].wt == 2 || a[i].wt == 5);

        if (a[i].wt == ADDON_WT_LEN)
        {
            TEST_ASSERT_TRUE(a[i].off >= off && a[i].off <= off + len);
            TEST_ASSERT_TRUE(a[i].len <= off + len - a[i].off);
            check(b, size, a[i].off, a[i].len);     /* nested: read again */
        }
    }
}

/* every cut and every start of @p b */
static void every_offset(const uint8_t *b, size_t len)
{
    for (size_t off = 0; off <= len; off++)
    {
        for (size_t l = 0; l <= len - off; l++)
        {
            check(b, len, off, l);
        }
    }
}

void test_wire_fuzz(void)
{
    static uint8_t seed[4][96];
    size_t seed_len[4] = { 0 };

    /* seeds made with the writers: each wire type, a nested message */
    for (int s = 0; s < 4; s++)
    {
        uint8_t *p = seed[s];
        size_t at = 0;

        for (int k = 0; k < 6 + s * 2 && at + 24 < sizeof(seed[s]); k++)
        {
            uint8_t wt = (uint8_t[]){ 0, 1, 2, 5 }[(k + s) % 4];

            at += addon_wire_put_tag(p + at, (uint32_t)(k * 37 + s + 1), wt);

            if (wt == 0)
            {
                at += addon_wire_put_varint(p + at, (uint64_t)rnd() << (k % 40));
            }
            else if (wt == 1 || wt == 5)
            {
                for (int i = 0; i < (wt == 1 ? 8 : 4); i++)
                {
                    p[at++] = (uint8_t)rnd();
                }
            }
            else
            {
                p[at++] = 4;                            /* a nested message: */
                p[at++] = 0x08;                         /* 1 and 2, varints  */
                p[at++] = (uint8_t)(rnd() & 0x7F);
                p[at++] = 0x10;
                p[at++] = (uint8_t)(rnd() & 0x7F);
            }
        }

        seed_len[s] = at;
        TEST_ASSERT_TRUE(read_all(p, at));               /* a seed is valid */
    }

    static uint8_t buf[128];

    for (int s = 0; s < 4; s++)
    {
        every_offset(seed[s], seed_len[s]);

        for (int m = 0; m < 400; m++)
        {
            size_t len = seed_len[s];

            memcpy(buf, seed[s], len);

            switch (rnd() % 4)
            {
                case 0:                                  /* a byte replaced */
                    buf[rnd() % len] = (uint8_t)rnd();
                    break;

                case 1:                                  /* a bit flipped */
                    buf[rnd() % len] ^= (uint8_t)(1u << (rnd() % 8));
                    break;

                case 2:                                  /* a byte inserted */
                {
                    size_t at = rnd() % (len + 1);

                    memmove(buf + at + 1, buf + at, len - at);
                    buf[at] = (uint8_t)rnd();
                    len++;
                    break;
                }

                default:                                 /* a byte removed */
                {
                    size_t at = rnd() % len;

                    memmove(buf + at, buf + at + 1, len - at - 1);
                    len--;
                    break;
                }
            }

            check(buf, len, 0, len);

            if (m % 20 == 0)
            {
                every_offset(buf, len);
            }
        }
    }

    /* random bytes of random lengths, read whole */
    for (int r = 0; r < 4000; r++)
    {
        size_t len = rnd() % sizeof(buf);

        for (size_t i = 0; i < len; i++)
        {
            buf[i] = (uint8_t)rnd();
        }

        check(buf, len, 0, len);
    }
}
