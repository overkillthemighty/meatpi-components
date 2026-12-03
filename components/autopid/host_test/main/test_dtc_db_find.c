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
 * @file test_dtc_db_find.c
 * @brief Host suite for the on-demand DTC database (autopid_dtc_db_find.c,
 *        2026-12-03): the bisecting lookup in a stored file through a
 *        reader (the edges, a torn file, 10,000 entries), the chunked
 *        serializer against ap_dtc_db_serialize, and the upper bound of
 *        the entries an upload holds. Run from test_main.c's app_main.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "autopid_private.h"

/* ---- an in-memory file behind a reader that watches every read ------------------------- */

typedef struct
{
    const char *data;
    size_t      len;
    int         reads;
    int         bad;        /* reads outside the file or over 128 bytes */
} mem_t;

static int mem_read(void *ctx, uint32_t off, char *buf, size_t n)
{
    mem_t *m = ctx;

    m->reads++;

    if (off >= m->len || n == 0 || n > 128)
    {
        m->bad++;
        return -1;
    }

    size_t k = (n < m->len - off) ? n : m->len - off;

    memcpy(buf, m->data + off, k);
    return (int)k;
}

static bool find_in(const char *data, size_t len, const char *code,
                    char *out, size_t cap, mem_t *m)
{
    m->data = data;
    m->len = len;
    m->reads = 0;
    m->bad = 0;
    return ap_dtc_db_find(mem_read, m, len, code, out, cap);
}

static const char *k_six =
    "#dtcdb1 6\n"
    "B1000\tECU internal fault\n"
    "C0035\tLeft front wheel speed\n"
    "P0171\tSystem too lean bank 1\n"
    "P0420\tCatalyst efficiency low\n"
    "P0420X\n"
    "U0100\tLost comm with ECM\n";

/* the good lines of k_six without the stray one, count fixed up */
static const char *k_five =
    "#dtcdb1 5\n"
    "B1000\tECU internal fault\n"
    "C0035\tLeft front wheel speed\n"
    "P0171\tSystem too lean bank 1\n"
    "P0420\tCatalyst efficiency low\n"
    "U0100\tLost comm with ECM\n";

void test_dtcfind_every_entry_and_the_misses(void)
{
    mem_t m;
    char d[96];
    const char *codes[] = { "B1000", "C0035", "P0171", "P0420", "U0100" };
    const char *descs[] = { "ECU internal fault", "Left front wheel speed",
                            "System too lean bank 1",
                            "Catalyst efficiency low",
                            "Lost comm with ECM" };

    for (int i = 0; i < 5; i++)
    {
        TEST_ASSERT_TRUE(find_in(k_five, strlen(k_five), codes[i], d,
                                 sizeof(d), &m));
        TEST_ASSERT_EQUAL_STRING(descs[i], d);
        TEST_ASSERT_EQUAL(0, m.bad);
    }

    /* before the first, between two, after the last, same prefix */
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "A0000", d,
                              sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "P0300", d,
                              sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "U9999", d,
                              sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "P0421", d,
                              sizeof(d), &m));
    TEST_ASSERT_EQUAL(0, m.bad);

    /* not 5 characters: refused before any read */
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "P042", d,
                              sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(k_five, strlen(k_five), "P04200", d,
                              sizeof(d), &m));
    TEST_ASSERT_EQUAL(0, m.reads);
    TEST_ASSERT_FALSE(ap_dtc_db_find(NULL, &m, 10, "P0420", d, sizeof(d)));
    TEST_ASSERT_FALSE(ap_dtc_db_find(mem_read, &m, 10, NULL, d,
                                     sizeof(d)));
}

void test_dtcfind_small_files(void)
{
    mem_t m;
    char d[96];
    const char *one = "#dtcdb1 1\nP0420\tCatalyst\n";
    const char *two = "#dtcdb1 2\nP0420\tCatalyst\nP0421\tWarm up\n";
    const char *none = "#dtcdb1 0\n";
    const char *nonl = "#dtcdb1 2\nP0420\tCatalyst\nP0421\tNo newline";
    const char *empty = "#dtcdb1 2\nP0420\t\nP0421\t\n";

    TEST_ASSERT_TRUE(find_in(one, strlen(one), "P0420", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL_STRING("Catalyst", d);
    TEST_ASSERT_FALSE(find_in(one, strlen(one), "P0419", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(one, strlen(one), "P0421", d, sizeof(d), &m));

    TEST_ASSERT_TRUE(find_in(two, strlen(two), "P0420", d, sizeof(d), &m));
    TEST_ASSERT_TRUE(find_in(two, strlen(two), "P0421", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL_STRING("Warm up", d);

    TEST_ASSERT_FALSE(find_in(none, strlen(none), "P0420", d, sizeof(d),
                              &m));

    /* the last line without its newline is still a line */
    TEST_ASSERT_TRUE(find_in(nonl, strlen(nonl), "P0421", d, sizeof(d),
                             &m));
    TEST_ASSERT_EQUAL_STRING("No newline", d);
    TEST_ASSERT_TRUE(find_in(nonl, strlen(nonl), "P0420", d, sizeof(d),
                             &m));

    /* empty descriptions */
    TEST_ASSERT_TRUE(find_in(empty, strlen(empty), "P0421", d, sizeof(d),
                             &m));
    TEST_ASSERT_EQUAL_STRING("", d);

    /* the output is cut to its capacity, NULL is allowed */
    TEST_ASSERT_TRUE(find_in(one, strlen(one), "P0420", d, 4, &m));
    TEST_ASSERT_EQUAL_STRING("Cat", d);
    TEST_ASSERT_TRUE(find_in(one, strlen(one), "P0420", NULL, 0, &m));
    TEST_ASSERT_EQUAL(0, m.bad);
}

void test_dtcfind_torn_and_malformed_files(void)
{
    mem_t m;
    char d[96];
    char big[600];
    size_t full = strlen(k_five);

    /* no header, a wrong header, a header with no end */
    TEST_ASSERT_FALSE(find_in("P0420\tx\n", 9, "P0420", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in("#dtcdb2 1\nP0420\tx\n", 18, "P0420", d,
                              sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in("#dtcdb1 1", 9, "P0420", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in("", 0, "P0420", d, sizeof(d), &m));

    /* the file cut at every length: never a read outside, a hit only
       with the right text */
    for (size_t cut = 0; cut <= full; cut++)
    {
        const char *codes[] = { "B1000", "C0035", "P0171", "P0420",
                                "U0100", "Z0000" };

        for (int i = 0; i < 6; i++)
        {
            bool hit = find_in(k_five, cut, codes[i], d, sizeof(d), &m);

            TEST_ASSERT_EQUAL(0, m.bad);

            if (hit)
            {
                TEST_ASSERT_TRUE(strstr(k_five, d) != NULL);
            }
        }
    }

    /* a line without its tab in the way of the search */
    (void)find_in(k_six, strlen(k_six), "U0100", d, sizeof(d), &m);
    TEST_ASSERT_EQUAL(0, m.bad);
    (void)find_in(k_six, strlen(k_six), "P0420", d, sizeof(d), &m);
    TEST_ASSERT_EQUAL(0, m.bad);
    TEST_ASSERT_FALSE(find_in(k_six, strlen(k_six), "P0420X", d, sizeof(d),
                              &m));

    /* a line far longer than any valid one: not found, no overrun */
    int w = snprintf(big, sizeof(big), "#dtcdb1 3\nP0001\ta\nP0002\t");

    memset(big + w, 'x', 400);
    w += 400;
    w += snprintf(big + w, sizeof(big) - (size_t)w, "\nP0003\tc\n");
    TEST_ASSERT_FALSE(find_in(big, (size_t)w, "P0002", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(big, (size_t)w, "P0003", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL(0, m.bad);

    /* a file of one endless line behind the header */
    memset(big, 'y', sizeof(big));
    memcpy(big, "#dtcdb1 1\n", 10);
    TEST_ASSERT_FALSE(find_in(big, sizeof(big), "P0420", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL(0, m.bad);

    /* a reader that fails */
    TEST_ASSERT_FALSE(ap_dtc_db_find(mem_read, &m, 4000000, "P0420", d,
                                     sizeof(d)));
}

void test_dtcfind_ten_thousand_entries(void)
{
    size_t cap = 10000 * 40 + 64;
    char *buf = malloc(cap);
    mem_t m;
    char d[96], want[96], code[6];
    size_t w;
    int worst = 0;

    TEST_ASSERT_NOT_NULL(buf);
    w = (size_t)snprintf(buf, cap, "#dtcdb1 10000\n");

    for (int i = 0; i < 10000; i++)
    {
        /* even numbers in hex: P0000, P0002 ... P4E1E */
        w += (size_t)snprintf(buf + w, cap - w, "P%04X\tentry %d%s\n",
                              i * 2, i, (i % 7 == 0) ? " (long text)" : "");
    }

    for (int i = 0; i < 10000; i++)
    {
        snprintf(code, sizeof(code), "P%04X", i * 2);
        snprintf(want, sizeof(want), "entry %d%s", i,
                 (i % 7 == 0) ? " (long text)" : "");
        TEST_ASSERT_TRUE(find_in(buf, w, code, d, sizeof(d), &m));
        TEST_ASSERT_EQUAL_STRING(want, d);
        TEST_ASSERT_EQUAL(0, m.bad);
        worst = (m.reads > worst) ? m.reads : worst;

        snprintf(code, sizeof(code), "P%04X", i * 2 + 1);   /* absent */
        TEST_ASSERT_FALSE(find_in(buf, w, code, d, sizeof(d), &m));
        TEST_ASSERT_EQUAL(0, m.bad);
    }

    TEST_ASSERT_FALSE(find_in(buf, w, "A0000", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(buf, w, "Z9999", d, sizeof(d), &m));

    /* about 2 probes a halving of 150 KB, never a scan */
    TEST_ASSERT_TRUE(worst <= 40);
    free(buf);
}

/* ---- the chunked serializer ----------------------------------------------------------------- */

void test_dtcfind_chunked_serializer_matches_serialize(void)
{
    static const char *in =
        "P0420,Catalyst efficiency below threshold\n"
        "P0171,\n"
        "U0100,Lost communication with ECM/PCM A\n"
        "B1000,ECU internal fault\n"
        "C0035,\"Left front wheel speed, circuit\"\n";
    char longline[500];
    char fmt[12], err[64];
    static char scratch[2048], ref[2048], got[2048];
    static ap_dtc_db_item_t items[16];
    const size_t sizes[] = { 1, 2, 7, 13, 50, 101, 102, 103, 500, 4096 };

    for (int variant = 0; variant < 2; variant++)
    {
        const char *src = in;

        if (variant == 1)
        {
            /* an entry at the longest the format keeps (95) */
            int w = snprintf(longline, sizeof(longline), "%s", in);

            snprintf(longline + w, sizeof(longline) - (size_t)w,
                     "P0700,%0120d\n", 7);
            src = longline;
        }

        int n = ap_dtc_db_import(src, strlen(src), scratch,
                                 sizeof(scratch), items, 16, fmt, err,
                                 sizeof(err));

        TEST_ASSERT_TRUE(n >= 5);

        size_t refw = ap_dtc_db_serialize(scratch, items, n, ref,
                                          sizeof(ref));

        TEST_ASSERT_TRUE(refw > 0);

        for (size_t si = 0; si < sizeof(sizes) / sizeof(sizes[0]); si++)
        {
            ap_dtc_db_ser_t st;
            size_t total = 0;
            size_t k;

            ap_dtc_db_ser_begin(&st, scratch, items, n);

            while ((k = ap_dtc_db_ser_next(&st, got + total, sizes[si])) > 0)
            {
                TEST_ASSERT_TRUE(k <= sizes[si]);
                total += k;
                TEST_ASSERT_TRUE(total <= refw);
            }

            TEST_ASSERT_EQUAL(refw, total);
            TEST_ASSERT_EQUAL_MEMORY(ref, got, refw);

            /* and it stays finished; a zero-size ask hands out nothing */
            TEST_ASSERT_EQUAL(0, ap_dtc_db_ser_next(&st, got, sizes[si]));
        }
    }

    /* no entries: the header alone */
    ap_dtc_db_ser_t st;
    size_t hw = ap_dtc_db_serialize(scratch, items, 0, ref, sizeof(ref));

    ap_dtc_db_ser_begin(&st, scratch, items, 0);
    TEST_ASSERT_EQUAL(hw, ap_dtc_db_ser_next(&st, got, sizeof(got)));
    TEST_ASSERT_EQUAL_MEMORY(ref, got, hw);
    ap_dtc_db_ser_begin(&st, scratch, items, 2);
    TEST_ASSERT_EQUAL(0, ap_dtc_db_ser_next(&st, got, 0));

    /* a stored file made in chunks is found by the bisecting lookup */
    int n = ap_dtc_db_import(in, strlen(in), scratch, sizeof(scratch),
                             items, 16, fmt, err, sizeof(err));
    mem_t m;
    char d[96];
    size_t total = 0, k;

    ap_dtc_db_ser_begin(&st, scratch, items, n);

    while ((k = ap_dtc_db_ser_next(&st, got + total, 5)) > 0)
    {
        total += k;
    }

    TEST_ASSERT_TRUE(find_in(got, total, "C0035", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL_STRING("Left front wheel speed, circuit", d);
}

/* ---- the entries an upload can hold ---------------------------------------- */

static void bound_covers(const char *in)
{
    char fmt[12], err[64];
    size_t len = strlen(in);
    size_t scap = len + AP_DTC_DESC_MAX + 16;
    char *scratch = malloc(scap);
    size_t bound = ap_dtc_db_entries_bound(in, len);
    ap_dtc_db_item_t *items = malloc(sizeof(*items) * AP_DTC_DB_ENTRIES_MAX);

    TEST_ASSERT_NOT_NULL(scratch);
    TEST_ASSERT_NOT_NULL(items);

    /* the real count with room for everything */
    int n = ap_dtc_db_import(in, len, scratch, scap, items,
                             AP_DTC_DB_ENTRIES_MAX, fmt, err, sizeof(err));

    TEST_ASSERT_TRUE(n > 0);
    TEST_ASSERT_TRUE(bound >= (size_t)n);
    TEST_ASSERT_TRUE(bound <= AP_DTC_DB_ENTRIES_MAX);

    /* and the same with the index sized to the bound */
    int n2 = ap_dtc_db_import(in, len, scratch, scap, items, bound, fmt,
                              err, sizeof(err));

    TEST_ASSERT_EQUAL(n, n2);
    free(scratch);
    free(items);
}

void test_dtcfind_entries_bound_covers_every_format(void)
{
    bound_covers("P0420\n");
    bound_covers("P0420");
    bound_covers("code,description\r\nP0420,\"Catalyst, low\"\r\n"
                 "p0171,Lean\r\n");
    bound_covers("C0035;Left front\nU0100;Lost\n");
    bound_covers("U0100\tLost comm\nB1000\tECU\n");
    bound_covers("B1000   ECU internal fault\nP0001 x\nP0002 y\n");
    bound_covers("P0420,a\rP0171,b\rP0300,c");     /* one line, one entry */
    bound_covers("{\"P0420\":\"a\",\"P0171\":\"b\"}");
    bound_covers("{\"P0420\":\"a\"\"P0171\":\"b\"\"P0300\":\"c\"}");
    bound_covers("  \n {\"P0420\":\"a\",\"P0171\":\"b\", \"x\":1}");
    bound_covers("[{\"code\":\"P0102\",\"description\":\"MAF low\"},"
                 "{\"dtc\":\"p0113\",\"desc\":\"IAT high\"}]");
    bound_covers("[{\"id\":\"P0102\"}{\"id\":\"P0113\"}{\"id\":\"P0114\"}]");
    bound_covers("[{\"id\":\"P0102\"},3,\"x\",{\"id\":\"P0113\"}]");
    bound_covers("P0420-00,second\nU0001,CAN\nP0420,first\n");
    TEST_ASSERT_EQUAL(1, ap_dtc_db_entries_bound("", 0));
}

void test_dtcfind_entries_bound_generated_and_capped(void)
{
    size_t cap = 30000 * 8 + 64;
    char *in = malloc(cap);
    size_t w = 0;

    TEST_ASSERT_NOT_NULL(in);

    /* a compact JSON map of 3000 entries, the least bytes an entry takes */
    in[w++] = '{';

    for (int i = 0; i < 3000; i++)
    {
        w += (size_t)snprintf(in + w, cap - w, "%s\"P%04X\":\"\"",
                              (i > 0) ? "," : "", i);
    }

    in[w++] = '}';
    in[w] = '\0';
    bound_covers(in);

    /* a text file of 25,000 five-character codes, no description */
    w = 0;

    for (int i = 0; i < 25000; i++)
    {
        w += (size_t)snprintf(in + w, cap - w, "P%04X\n", i);
    }

    TEST_ASSERT_EQUAL(AP_DTC_DB_ENTRIES_MAX,
                      ap_dtc_db_entries_bound(in, w));
    bound_covers(in);
    free(in);
}

/* ---- descriptions of the longest size ------------------------------------------------------- */

void test_dtcfind_descriptions_of_exactly_the_longest_size(void)
{
    size_t cap = 3000 * 120;
    char *buf = malloc(cap);
    mem_t m;
    char d[AP_DTC_DESC_MAX + 1], want[AP_DTC_DESC_MAX + 1], code[6];
    size_t w;

    TEST_ASSERT_NOT_NULL(buf);
    memset(want, 'd', AP_DTC_DESC_MAX);
    want[AP_DTC_DESC_MAX] = '\0';
    w = (size_t)snprintf(buf, cap, "#dtcdb1 3000\n");

    /* every line 102 bytes: the longest a stored file holds */
    for (int i = 0; i < 3000; i++)
    {
        w += (size_t)snprintf(buf + w, cap - w, "P%04X\t%s\n", i, want);
    }

    for (int i = 0; i < 3000; i += 7)
    {
        snprintf(code, sizeof(code), "P%04X", i);
        TEST_ASSERT_TRUE(find_in(buf, w, code, d, sizeof(d), &m));
        TEST_ASSERT_EQUAL_STRING(want, d);
        TEST_ASSERT_EQUAL(0, m.bad);
    }

    TEST_ASSERT_TRUE(find_in(buf, w, "P0000", d, sizeof(d), &m));
    TEST_ASSERT_TRUE(find_in(buf, w, "P0BB7", d, sizeof(d), &m));
    TEST_ASSERT_FALSE(find_in(buf, w, "P0BB8", d, sizeof(d), &m));

    /* the same at the end of a file with no final newline */
    TEST_ASSERT_TRUE(find_in(buf, w - 1, "P0BB7", d, sizeof(d), &m));
    TEST_ASSERT_EQUAL_STRING(want, d);

    /* one character more is a line no stored file holds */
    const char *over =
        "#dtcdb1 2\nP0001\tx\nP0002\t"
        "0123456789012345678901234567890123456789012345678901234567890123"
        "456789012345678901234567890123456789\n";

    TEST_ASSERT_FALSE(find_in(over, strlen(over), "P0002", d, sizeof(d),
                              &m));
    TEST_ASSERT_EQUAL(0, m.bad);
    free(buf);
}

/* ---- the search's line splitter ------------------------------------------------------------- */

typedef struct
{
    char   text[16][128];
    size_t len[16];
    int    n;
} lines_t;

static void collect(void *ctx, const char *line, size_t len)
{
    lines_t *l = ctx;

    if (l->n < 16 && len < 128)
    {
        memcpy(l->text[l->n], line, len);
        l->text[l->n][len] = '\0';
        l->len[l->n++] = len;
    }
}

void test_dtcfind_split_across_reads_and_no_final_newline(void)
{
    const char *file = "#dtcdb1 3\nP0001\tone\nP0002\ttwo\nP0003\tthree";
    size_t flen = strlen(file);

    /* the file handed over in reads of every size, a 20-byte buffer */
    for (size_t step = 1; step <= flen; step++)
    {
        char buf[20];
        lines_t l = { .n = 0 };
        size_t keep = 0, at = 0;
        bool drop = false;

        while (true)
        {
            size_t want = sizeof(buf) - keep;
            size_t got = (flen - at < step) ? flen - at : step;

            if (got > want)
            {
                got = want;
            }

            memcpy(buf + keep, file + at, got);
            at += got;
            keep = ap_dtc_db_split(buf, keep + got, sizeof(buf), got == 0,
                                   collect, &l, &drop);

            if (got == 0)
            {
                break;
            }
        }

        TEST_ASSERT_EQUAL(4, l.n);
        TEST_ASSERT_EQUAL_STRING("#dtcdb1 3", l.text[0]);
        TEST_ASSERT_EQUAL_STRING("P0002\ttwo", l.text[2]);
        TEST_ASSERT_EQUAL_STRING("P0003\tthree", l.text[3]);     /* last */
    }

    /* a final newline makes no empty extra line out of the rest */
    char b2[] = "a\nb\n";
    lines_t l2 = { .n = 0 };
    bool d2 = false, d3 = false;

    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b2, 4, sizeof(b2), false, collect,
                                         &l2, &d2));
    TEST_ASSERT_EQUAL(2, l2.n);
    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b2, 0, sizeof(b2), true, collect,
                                         &l2, &d2));
    TEST_ASSERT_EQUAL(0, l2.len[2]);        /* the empty rest, length 0 */

    /* a rest that fills the buffer (no newline in it) is dropped */
    char b3[8];
    lines_t l3 = { .n = 0 };

    memset(b3, 'x', sizeof(b3));
    TEST_ASSERT_EQUAL(0, ap_dtc_db_split(b3, sizeof(b3), sizeof(b3), false,
                                         collect, &l3, &d3));
    TEST_ASSERT_EQUAL(0, l3.n);
    TEST_ASSERT_TRUE(d3);
}

/* ---- the files found: name order, flash before the card, the cap ------------------------- */

void test_dtcfind_file_set_order_and_cap(void)
{
    ap_dbf_set_t set;

    ap_dtc_dbf_set_init(&set, "b");
    ap_dtc_dbf_set_add(&set, "c", false, 30);
    ap_dtc_dbf_set_add(&set, "a", true, 10);
    ap_dtc_dbf_set_add(&set, "b", true, 21);
    ap_dtc_dbf_set_add(&set, "b", false, 20);
    TEST_ASSERT_EQUAL(4, set.n);
    TEST_ASSERT_EQUAL(4, set.total);
    TEST_ASSERT_EQUAL_STRING("a", set.f[0].name);
    TEST_ASSERT_TRUE(set.f[0].sd);
    TEST_ASSERT_EQUAL_STRING("b", set.f[1].name);
    TEST_ASSERT_FALSE(set.f[1].sd);                 /* flash first   */
    TEST_ASSERT_EQUAL(20, set.f[1].size);
    TEST_ASSERT_EQUAL_STRING("b", set.f[2].name);
    TEST_ASSERT_TRUE(set.f[2].sd);
    TEST_ASSERT_EQUAL_STRING("c", set.f[3].name);
    TEST_ASSERT_TRUE(set.has[0] && set.has[1]);

    /* ten names in a bad order: the first eight by name kept, all
       counted, and a name that falls off is still found by `match` */
    const char *names[] = { "n5", "n9", "n1", "n7", "n3", "n0", "n8", "n2",
                            "n6", "n4" };

    ap_dtc_dbf_set_init(&set, "n9");

    for (int i = 0; i < 10; i++)
    {
        ap_dtc_dbf_set_add(&set, names[i], i % 2 == 1, 100 + (size_t)i);
    }

    TEST_ASSERT_EQUAL(AP_DTC_DB_MAX, set.n);
    TEST_ASSERT_EQUAL(10, set.total);
    TEST_ASSERT_EQUAL_STRING("n0", set.f[0].name);
    TEST_ASSERT_EQUAL_STRING("n7", set.f[7].name);
    TEST_ASSERT_TRUE(set.has[1] && !set.has[0]);    /* n9 on the card */

    for (int i = 1; i < set.n; i++)
    {
        TEST_ASSERT_TRUE(strcmp(set.f[i - 1].name, set.f[i].name) < 0);
    }
}

/* ---- an overlong line is dropped whole, its tail too ------------------------ */

/** Hand @p file over in reads of @p step through a buffer of @p cap, as
 *  the search does; @return whether a line was dropped. */
static bool feed(const char *file, size_t flen, size_t step, size_t cap,
                 lines_t *l)
{
    char buf[256];
    size_t keep = 0, at = 0;
    bool drop = false, dropped = false;

    TEST_ASSERT_TRUE(cap <= sizeof(buf));

    while (true)
    {
        size_t got = (flen - at < step) ? flen - at : step;

        if (got > cap - keep)
        {
            got = cap - keep;
        }

        memcpy(buf + keep, file + at, got);
        at += got;
        keep = ap_dtc_db_split(buf, keep + got, cap, got == 0, collect, l,
                               &drop);
        dropped = dropped || drop;

        if (got == 0)
        {
            break;
        }
    }

    return dropped;
}

void test_dtcfind_overlong_line_is_dropped_with_its_tail(void)
{
    /* 40 characters in a line, a buffer of 16: the line fills it before
       its newline comes, and what is left of the line must not turn up
       as a line of its own */
    const char *file =
        "P0001\tok\n"
        "P0002\t0123456789012345678901234567890123\n"
        "P0003\tfine\n";

    for (size_t step = 1; step <= 40; step += 3)
    {
        lines_t l = { .n = 0 };

        TEST_ASSERT_TRUE(feed(file, strlen(file), step, 16, &l));
        TEST_ASSERT_TRUE(l.n == 2 || (l.n == 3 && l.len[2] == 0)); /* + the empty rest */
        TEST_ASSERT_EQUAL_STRING("P0001\tok", l.text[0]);
        TEST_ASSERT_EQUAL_STRING("P0003\tfine", l.text[1]);
    }

    /* the tail of the long line without any newline behind it */
    lines_t l2 = { .n = 0 };

    TEST_ASSERT_TRUE(feed("P0001\tok\nxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", 39, 5,
                          16, &l2));
    TEST_ASSERT_EQUAL(1, l2.n);
}

/* ---- the longest line (102 bytes) last, with no final newline -------------------------------- */

void test_dtcfind_search_longest_line_at_the_end_without_newline(void)
{
    char file[1500];
    char want[AP_DTC_DESC_MAX + 1];
    size_t w = 0;
    const size_t caps[] = { 110, 128, 256 };

    memset(want, 'z', AP_DTC_DESC_MAX);
    want[AP_DTC_DESC_MAX] = '\0';
    w += (size_t)snprintf(file, sizeof(file), "#dtcdb1 9\n");

    for (int i = 0; i < 8; i++)
    {
        w += (size_t)snprintf(file + w, sizeof(file) - w, "P000%d\tshort %d\n",
                              i, i);
    }

    w += (size_t)snprintf(file + w, sizeof(file) - w, "P0009\t%s", want);

    for (size_t ci = 0; ci < sizeof(caps) / sizeof(caps[0]); ci++)
    {
        for (size_t step = 1; step <= 120; step += 7)
        {
            lines_t l = { .n = 0 };

            TEST_ASSERT_FALSE(feed(file, w, step, caps[ci], &l));
            TEST_ASSERT_EQUAL(10, l.n);             /* header + 9 lines */
            TEST_ASSERT_EQUAL(101, l.len[9]);   /* 102 with its newline */
            TEST_ASSERT_EQUAL_MEMORY("P0009\t", l.text[9], 6);
            TEST_ASSERT_EQUAL_STRING(want, l.text[9] + 6);
        }
    }
}

void run_dtc_db_find_tests(void)
{
    RUN_TEST(test_dtcfind_every_entry_and_the_misses);
    RUN_TEST(test_dtcfind_small_files);
    RUN_TEST(test_dtcfind_torn_and_malformed_files);
    RUN_TEST(test_dtcfind_ten_thousand_entries);
    RUN_TEST(test_dtcfind_chunked_serializer_matches_serialize);
    RUN_TEST(test_dtcfind_entries_bound_covers_every_format);
    RUN_TEST(test_dtcfind_entries_bound_generated_and_capped);
    RUN_TEST(test_dtcfind_descriptions_of_exactly_the_longest_size);
    RUN_TEST(test_dtcfind_split_across_reads_and_no_final_newline);
    RUN_TEST(test_dtcfind_file_set_order_and_cap);
    RUN_TEST(test_dtcfind_overlong_line_is_dropped_with_its_tail);
    RUN_TEST(test_dtcfind_search_longest_line_at_the_end_without_newline);
}
