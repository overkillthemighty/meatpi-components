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
 * @file test_wca.c
 * @brief The .wca package reader (2026-12-29): a valid package fed whole,
 *        in 1-, 513- and 700-byte pieces; the end (blocks, record padding,
 *        none); every refusal with its exact sentence; the caps; the cut
 *        packages; the glue's own refusals; the firmware check.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_wca.h"

#define S_ARCHIVE "the package is not a .wca file (a tar archive in ustar format)"
#define S_NOT_PLAIN \
    "the package holds something other than plain files (folders, links and " \
    "extended headers are not allowed)"
#define S_NOT_TOP "the package's files must sit at its top level, without folders"
#define S_FIRST "manifest.json must be the first file of the package"
#define S_TRUNC "the package ends in the middle of a file"
#define UI_CAP 4096

/* ---- a tar writer ------------------------------------------------------- */

static uint8_t s_tar[256 * 1024];
static size_t s_len;

typedef struct
{
    char        type;       /* 0: '0'                                      */
    bool        nul_type;   /* an old tar's regular file                  */
    const char *prefix;
    bool        bad_sum;
    bool        bad_magic;
    bool        gnu_magic;
} opt_t;

static void tar_start(void)
{
    s_len = 0;
    memset(s_tar, 0, sizeof(s_tar));
}

static void tar_file(const char *name, size_t size, const opt_t *o)
{
    uint8_t *h = s_tar + s_len;
    uint32_t sum = 0;

    snprintf((char *)h, 100, "%s", name);
    memcpy(h + 100, "0000644", 8);
    memcpy(h + 108, "0000000", 8);
    memcpy(h + 116, "0000000", 8);
    snprintf((char *)h + 124, 12, "%011o", (unsigned)size);
    memcpy(h + 136, "00000000000", 12);
    h[156] = (o != NULL && o->nul_type) ? 0
             : (o != NULL && o->type != 0) ? (uint8_t)o->type : '0';

    if (o != NULL && o->gnu_magic)
    {
        memcpy(h + 257, "ustar  ", 8);
    }
    else if (o == NULL || !o->bad_magic)
    {
        memcpy(h + 257, "ustar\0" "00", 8);
    }
    else
    {
        memcpy(h + 257, "ustar!" "00", 8);
    }

    if (o != NULL && o->prefix != NULL)
    {
        snprintf((char *)h + 345, 155, "%s", o->prefix);
    }

    memset(h + 148, ' ', 8);

    for (size_t i = 0; i < 512; i++)
    {
        sum += h[i];
    }

    snprintf((char *)h + 148, 8, "%06o", (unsigned)((o != NULL && o->bad_sum)
                                                   ? sum + 1 : sum));
    h[155] = ' ';

    size_t body = (size + 511) / 512 * 512;

    for (size_t i = 0; i < size; i++)
    {
        s_tar[s_len + 512 + i] = (uint8_t)('a' + (i % 23));
    }

    s_len += 512 + body;
}

static void tar_end(void)
{
    s_len += 1024;
}

/* ---- running a package -------------------------------------------------- */

static char s_log[1024];
static uint32_t s_sum;
static const char *s_refuse_begin;
static const char *s_refuse_end;

static const char *on_begin(void *ctx, const char *name, size_t size)
{
    (void)ctx;
    s_sum = 0;
    snprintf(s_log + strlen(s_log), sizeof(s_log) - strlen(s_log), "B:%s:%u|",
             name, (unsigned)size);
    return s_refuse_begin;
}

static const char *on_data(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;

    for (size_t i = 0; i < n; i++)
    {
        s_sum = s_sum * 31 + d[i];
    }

    return NULL;
}

static const char *on_end(void *ctx, const char *name)
{
    (void)ctx;
    snprintf(s_log + strlen(s_log), sizeof(s_log) - strlen(s_log), "E:%s:%u|",
             name, (unsigned)s_sum);
    return s_refuse_end;
}

static const addon_wca_ops_t OPS = { on_begin, on_data, on_end };

static addon_wca_t s_w;

/* the package in pieces of @p chunk bytes: NULL, or the sentence */
static const char *run(size_t chunk)
{
    const char *r = NULL;

    s_log[0] = '\0';
    addon_wca_init(&s_w, UI_CAP);

    for (size_t at = 0; at < s_len && r == NULL; at += chunk)
    {
        size_t n = (s_len - at < chunk) ? s_len - at : chunk;

        r = addon_wca_feed(&s_w, s_tar + at, n, &OPS, NULL);
    }

    return (r != NULL) ? r : addon_wca_finish(&s_w);
}

static void refused(const char *want)
{
    TEST_ASSERT_EQUAL_STRING(want, run(s_len));
    TEST_ASSERT_EQUAL_STRING(want, run(1));      /* the same in 1-byte pieces */
}

static void ok_both(void)
{
    TEST_ASSERT_NULL(run(s_len));
    TEST_ASSERT_NULL(run(1));
}

static void four_files(void)
{
    tar_start();
    tar_file("manifest.json", 300, NULL);
    tar_file("ui.json", 1000, NULL);
    tar_file("main.be", 512, NULL);
    tar_file("util.be", 0, NULL);
}

/* ---- the cases that pass -------------------------------------------------- */

void test_wca_valid_in_any_pieces(void)
{
    char whole[1024];

    four_files();
    tar_end();
    TEST_ASSERT_NULL(run(s_len));
    strcpy(whole, s_log);
    TEST_ASSERT_NOT_NULL(strstr(whole, "B:manifest.json:300|"));
    TEST_ASSERT_NOT_NULL(strstr(whole, "B:util.be:0|E:util.be:0|"));
    TEST_ASSERT_EQUAL_UINT(300, s_w.mlen);
    TEST_ASSERT_TRUE(s_w.manifest_done);

    size_t pieces[] = { 1, 7, 511, 512, 513, 700, 1024 };

    for (size_t i = 0; i < sizeof(pieces) / sizeof(pieces[0]); i++)
    {
        TEST_ASSERT_NULL(run(pieces[i]));
        TEST_ASSERT_EQUAL_STRING(whole, s_log);
    }

    size_t len = 0;
    const char *m = addon_wca_manifest(&s_w, &len);

    TEST_ASSERT_EQUAL_UINT(300, len);
    TEST_ASSERT_EQUAL_CHAR('a', m[0]);
    TEST_ASSERT_EQUAL_CHAR('\0', m[300]);
    TEST_ASSERT_NULL(addon_wca_main_check(&s_w, "main.be"));
    TEST_ASSERT_NULL(addon_wca_main_check(&s_w, "util.be"));
}

void test_wca_dot_slash_and_gnu_magic(void)
{
    opt_t gnu = { .gnu_magic = true };

    tar_start();
    tar_file("./manifest.json", 10, NULL);
    tar_file("./main.be", 10, &gnu);
    tar_end();
    ok_both();
    TEST_ASSERT_NOT_NULL(strstr(s_log, "B:manifest.json:10|"));
    TEST_ASSERT_NOT_NULL(strstr(s_log, "B:main.be:10|"));
    TEST_ASSERT_EQUAL_UINT(2, s_w.n_files);
}

void test_wca_the_end(void)
{
    /* no end blocks: the body ends exactly after the last padding */
    four_files();
    ok_both();

    /* two zero blocks, then the record padding of tar to 10240 */
    four_files();
    tar_end();
    s_len = (s_len + 10239) / 10240 * 10240;
    ok_both();
    TEST_ASSERT_NULL(run(700));

    /* a non-zero byte after the end blocks, in the padding or far on */
    four_files();
    tar_end();
    s_tar[s_len + 5] = 1;
    s_len += 10;
    refused(S_ARCHIVE);
    s_tar[s_len - 5] = 0;
    s_len = (s_len + 10239) / 10240 * 10240;
    s_tar[s_len - 1] = 7;
    refused(S_ARCHIVE);
    s_tar[s_len - 1] = 0;
    ok_both();

    /* only one zero block: the end is not followed by a second */
    four_files();
    s_len += 512;
    refused(S_ARCHIVE);

    /* a header after a zero block */
    four_files();
    s_len += 512;
    tar_file("more.be", 1, NULL);
    refused(S_ARCHIVE);
}

void test_wca_max_is_a_whole_record(void)
{
    TEST_ASSERT_EQUAL_UINT(0, ADDON_WCA_MAX % 10240);
    TEST_ASSERT_TRUE(ADDON_WCA_MAX >= ADDON_WCA_RAW);
    TEST_ASSERT_TRUE(ADDON_WCA_MAX - ADDON_WCA_RAW < 10240);
    TEST_ASSERT_EQUAL_UINT(204800, ADDON_WCA_MAX);
}

/* ---- the headers ------------------------------------------------------- */

void test_wca_header_refusals(void)
{
    opt_t sum = { .bad_sum = true };
    opt_t magic = { .bad_magic = true };

    tar_start();
    tar_file("manifest.json", 10, &sum);
    refused(S_ARCHIVE);
    tar_start();
    tar_file("manifest.json", 10, &magic);
    refused(S_ARCHIVE);

    /* not a tar at all */
    memset(s_tar, 'x', 1024);
    s_len = 1024;
    refused(S_ARCHIVE);
}

void test_wca_type_refusals(void)
{
    static const char TYPES[] = { '5', '2', '1', 'x', 'g', 'L', 'K', '3', '7' };

    for (size_t i = 0; i < sizeof(TYPES); i++)
    {
        opt_t o = { .type = TYPES[i] };

        tar_start();
        tar_file("manifest.json", 10, NULL);
        tar_file("main.be", 0, &o);
        refused(S_NOT_PLAIN);
    }

    opt_t nul = { .nul_type = true };

    tar_start();
    tar_file("manifest.json", 10, &nul);
    tar_file("main.be", 10, &nul);
    ok_both();
}

void test_wca_name_refusals(void)
{
    opt_t prefix = { .prefix = "dir" };
    char sentence[160];

    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("a/b.be", 1, NULL);
    refused(S_NOT_TOP);
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("../x.be", 1, NULL);
    refused(S_NOT_TOP);
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("./sub/x.be", 1, NULL);
    refused(S_NOT_TOP);
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("main.be", 1, &prefix);
    refused(S_NOT_TOP);

    static const char *const BAD[] =
    {
        "kv.json", "disabled", ".hidden.be", ".be", "Upper.be", "a b.be",
        "main.bex", "main.txt", "manifest.JSON", "..", "a..be",
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        tar_start();
        tar_file("manifest.json", 10, NULL);
        tar_file(BAD[i], 1, NULL);
        snprintf(sentence, sizeof(sentence), "the package holds a file an "
                 "add-on cannot have: %s (allowed: manifest.json, ui.json and "
                 ".be files)", BAD[i]);
        refused(sentence);
    }

    /* a name of 31 characters is a .be file, of 32 it is not */
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("abcdefghijklmnopqrstuvwxyz0.be", 1, NULL);     /* 30 */
    tar_file("abcdefghijklmnopqrstuvwxyz01.be", 1, NULL);    /* 31 */
    ok_both();
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("abcdefghijklmnopqrstuvwxyz012.be", 1, NULL);   /* 32 */
    refused("the package holds a file an add-on cannot have: "
            "abcdefghijklmnopqrstuvwxyz012.b (allowed: manifest.json, ui.json "
            "and .be files)");

    /* a name that is not printable ASCII is shown with ? */
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("a\x01\xff.be", 1, NULL);
    refused("the package holds a file an add-on cannot have: a??.be (allowed: "
            "manifest.json, ui.json and .be files)");
}

void test_wca_order_duplicates_count(void)
{
    tar_start();
    tar_file("main.be", 10, NULL);
    tar_file("manifest.json", 10, NULL);
    refused(S_FIRST);

    tar_start();
    tar_file("ui.json", 10, NULL);
    refused(S_FIRST);

    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("main.be", 1, NULL);
    tar_file("main.be", 1, NULL);
    refused("the package holds main.be twice");

    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("manifest.json", 10, NULL);
    refused("the package holds manifest.json twice");

    /* 32 files pass, the 33rd is refused */
    tar_start();
    tar_file("manifest.json", 1, NULL);

    for (int i = 1; i < 32; i++)
    {
        char n[16];

        snprintf(n, sizeof(n), "f%d.be", i);
        tar_file(n, 1, NULL);
    }

    ok_both();
    tar_file("f99.be", 1, NULL);
    refused("the package holds more than 32 files");
}

void test_wca_size_caps(void)
{
    tar_start();
    tar_file("manifest.json", ADDON_MANIFEST_MAX, NULL);
    ok_both();
    tar_start();
    tar_file("manifest.json", ADDON_MANIFEST_MAX + 1, NULL);
    refused("manifest.json is larger than 4 KB");

    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("ui.json", UI_CAP, NULL);
    ok_both();
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("ui.json", UI_CAP + 1, NULL);
    refused(ADDON_ERR_UI_BIG);

    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("a.be", ADDON_SRC_MAX - 5, NULL);
    tar_file("b.be", 5, NULL);
    ok_both();
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("a.be", ADDON_SRC_MAX - 5, NULL);
    tar_file("b.be", 6, NULL);
    refused("the add-on's .be files together are larger than 96 KB");
    tar_start();
    tar_file("manifest.json", 10, NULL);
    tar_file("a.be", ADDON_SRC_MAX + 1, NULL);
    refused("the add-on's .be files together are larger than 96 KB");
}

void test_wca_cut_packages(void)
{
    /* inside a file's data, inside its padding, inside a header */
    tar_start();
    tar_file("manifest.json", 600, NULL);
    s_len = 512 + 100;
    TEST_ASSERT_EQUAL_STRING(S_TRUNC, run(s_len));
    s_len = 512 + 600 + 3;                      /* in the padding */
    TEST_ASSERT_EQUAL_STRING(S_TRUNC, run(1));
    tar_start();
    tar_file("manifest.json", 600, NULL);
    tar_file("main.be", 5, NULL);
    s_len = 2100;                               /* in main.be's padding */
    TEST_ASSERT_EQUAL_STRING(S_TRUNC, run(700));
    s_len = 2050;
    TEST_ASSERT_EQUAL_STRING(S_TRUNC, run(700));   /* in main.be's data */
    s_len = 1636;
    TEST_ASSERT_EQUAL_STRING(S_TRUNC, run(700));   /* in a header */

    /* nothing at all */
    s_len = 0;
    TEST_ASSERT_EQUAL_STRING(S_FIRST, run(1));
    s_len = 1024;
    memset(s_tar, 0, 1024);
    TEST_ASSERT_EQUAL_STRING(S_FIRST, run(1024));
}

void test_wca_main_file(void)
{
    four_files();
    TEST_ASSERT_NULL(run(512));
    TEST_ASSERT_EQUAL_STRING(
        "the package has no other.be (the manifest's main file)",
        addon_wca_main_check(&s_w, "other.be"));
}

/* ---- the glue's own refusals ------------------------------------------- */

void test_wca_callbacks_refuse(void)
{
    four_files();
    tar_end();
    s_refuse_begin = "the add-on's files could not be written";
    TEST_ASSERT_EQUAL_STRING(s_refuse_begin, run(s_len));
    TEST_ASSERT_EQUAL_STRING(s_refuse_begin, run(1));
    /* sticky: more bytes change nothing */
    TEST_ASSERT_EQUAL_STRING(s_refuse_begin,
                             addon_wca_feed(&s_w, s_tar, 512, &OPS, NULL));
    s_refuse_begin = NULL;

    s_refuse_end = "manifest.json: id must be 1 to 15 of a-z, 0-9 and _";
    TEST_ASSERT_EQUAL_STRING(s_refuse_end, run(700));
    /* the manifest's end stops the package: no later file began */
    TEST_ASSERT_NULL(strstr(s_log, "B:ui.json"));
    s_refuse_end = NULL;
    TEST_ASSERT_NULL(run(700));
}

/* ---- the firmware check -------------------------------------------------- */

void test_wca_firmware(void)
{
    char buf[160];

    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(">=6.0.0",
                                                          "6.0.0-beta.1924"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(">=5.9.12",
                                                          "6.0.0-beta.1924"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(">=6.0.0", "6.0.1"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(">=6.0.0", "6.1.0"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(">=6.0.0", "10.0.0"));
    TEST_ASSERT_EQUAL(ADDON_WCA_E_FW_NEEDS,
                      addon_wca_firmware_ok(">=6.1.0", "6.0.0-beta.1924"));
    TEST_ASSERT_EQUAL(ADDON_WCA_E_FW_NEEDS,
                      addon_wca_firmware_ok(">=6.0.1", "6.0.0"));
    TEST_ASSERT_EQUAL(ADDON_WCA_E_FW_NEEDS,
                      addon_wca_firmware_ok(">=10.0.0", "9.9.9"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok("", "6.0.0"));
    TEST_ASSERT_EQUAL(ADDON_WCA_OK, addon_wca_firmware_ok(NULL, "6.0.0"));

    static const char *const FORM[] =
    {
        "6.0", ">=6.0", "6.0.0", ">6.0.0", "=6.0.0", ">=6.0.0.1", ">=a.b.c",
        ">=6.0.0-beta", ">= 6.0.0", ">=6..0", ">=", ">=6.0.0 ",
    };

    for (size_t i = 0; i < sizeof(FORM) / sizeof(FORM[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ADDON_WCA_E_FW_FORM,
                                  addon_wca_firmware_ok(FORM[i], "6.0.0"),
                                  FORM[i]);
    }

    TEST_ASSERT_EQUAL_STRING(
        "this add-on needs firmware >=6.1.0; this unit runs 6.0.0-beta.1924",
        addon_wca_text(ADDON_WCA_E_FW_NEEDS, ">=6.1.0", "6.0.0-beta.1924", buf,
                       sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING(
        "the manifest's firmware must be empty or >=X.Y.Z",
        addon_wca_text(ADDON_WCA_E_FW_FORM, NULL, NULL, buf, sizeof(buf)));
}

/* ---- the route and the pure parts of the install -------------------------- */

static void route_install(const char *uri, addon_route_t want,
                          const char *query)
{
    char id[32];
    const char *q = NULL;

    TEST_ASSERT_EQUAL_MESSAGE(want, addon_route_parse(uri, id, sizeof(id), &q),
                              uri);

    if (want == ADDON_ROUTE_INSTALL)
    {
        TEST_ASSERT_EQUAL_STRING_MESSAGE("", id, uri);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(query, q, uri);
    }
}

void test_wca_route(void)
{
    route_install("/api/addons/install", ADDON_ROUTE_INSTALL, "");
    route_install("/api/addons/install?x=1", ADDON_ROUTE_INSTALL, "x=1");

    /* only that exact path: other ids and tails keep their routes */
    route_install("/api/addons/installer", ADDON_ROUTE_UNINSTALL, "");
    route_install("/api/addons/install/", ADDON_ROUTE_BAD, "");
    /* the id "install" is refused by the manifest check: the old tails parse */
    route_install("/api/addons/install/ui", ADDON_ROUTE_UI, "");
    route_install("/api/addons/install/settings", ADDON_ROUTE_SETTINGS, "");
    route_install("/api/addons/xinstall", ADDON_ROUTE_UNINSTALL, "");
    route_install("/api/addons/hello/install", ADDON_ROUTE_BAD, "");
}

void test_wca_package_names(void)
{
    TEST_ASSERT_TRUE(addon_wca_is_package_name("manifest.json"));
    TEST_ASSERT_TRUE(addon_wca_is_package_name("ui.json"));
    TEST_ASSERT_TRUE(addon_wca_is_package_name("main.be"));
    TEST_ASSERT_TRUE(addon_wca_is_package_name("Other_File.be"));
    TEST_ASSERT_FALSE(addon_wca_is_package_name("kv.json"));
    TEST_ASSERT_FALSE(addon_wca_is_package_name("disabled"));
    TEST_ASSERT_FALSE(addon_wca_is_package_name("notes.txt"));
    TEST_ASSERT_FALSE(addon_wca_is_package_name("main.be.tmp"));
    TEST_ASSERT_FALSE(addon_wca_is_package_name("be"));
}

void test_wca_install_text(void)
{
    char buf[200];

    TEST_ASSERT_EQUAL_STRING("the package's size is needed (Content-Length)",
                             ADDON_WCA_ERR_LENGTH);
    TEST_ASSERT_EQUAL_STRING("another add-on is being installed",
                             ADDON_WCA_ERR_BUSY);
    TEST_ASSERT_EQUAL_STRING(
        "the add-on's own files could not be kept: nothing was changed",
        ADDON_WCA_ERR_KEEP);
    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_BIG,
             (unsigned)(ADDON_WCA_MAX / 1024));
    TEST_ASSERT_EQUAL_STRING("the package is larger than 200 KB", buf);
    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_FULL, ADDON_MAX);
    TEST_ASSERT_EQUAL_STRING(
        "8 add-ons are installed already: the most this firmware runs", buf);

    TEST_ASSERT_EQUAL_UINT(21, addon_wca_audit(buf, sizeof(buf), "hello",
                                               "1.0.0", false));
    TEST_ASSERT_EQUAL_STRING("hello installed 1.0.0", buf);
    (void)addon_wca_audit(buf, sizeof(buf), "hello", "1.0.1", true);
    TEST_ASSERT_EQUAL_STRING("hello upgraded 1.0.1", buf);
    /* the log's detail is 32 bytes: cut, never overrun */
    TEST_ASSERT_EQUAL_UINT(31, addon_wca_audit(buf, 32, "abcdefghijklmno",
                                               "1.2.3-beta.99999", true));
    TEST_ASSERT_EQUAL_UINT(31, strlen(buf));
}

void test_wca_answer(void)
{
    char buf[256];
    size_t n;

    n = addon_wca_answer(buf, sizeof(buf), "hello", "1.0.0", "Hello", "", false,
                         false);
    TEST_ASSERT_EQUAL_STRING(
        "{\"installed\":\"hello\",\"version\":\"1.0.0\",\"name\":\"Hello\","
        "\"upgrade\":false,\"from\":\"\",\"settings\":\"new\","
        "\"restart_needed\":true}", buf);
    TEST_ASSERT_EQUAL_UINT(strlen(buf), n);

    n = addon_wca_answer(buf, sizeof(buf), "hello", "1.1.0", "Hello", "1.0.0",
                         true, true);
    TEST_ASSERT_EQUAL_STRING(
        "{\"installed\":\"hello\",\"version\":\"1.1.0\",\"name\":\"Hello\","
        "\"upgrade\":true,\"from\":\"1.0.0\",\"settings\":\"kept\","
        "\"restart_needed\":true}", buf);
    TEST_ASSERT_EQUAL_UINT(strlen(buf), n);

    /* a name with a quote, a backslash and a control character */
    (void)addon_wca_answer(buf, sizeof(buf), "q", "1", "a\"b\\c\nd", "", false,
                           false);
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"name\":\"a\\\"b\\\\c?d\""));

    /* it never overruns a small buffer: 0, and a string */
    for (size_t cap = 1; cap < 120; cap++)
    {
        char small[120];

        memset(small, 'x', sizeof(small));
        n = addon_wca_answer(small, cap, "hello", "1.1.0", "Hello", "1.0.0",
                             true, true);

        if (n == 0)
        {
            TEST_ASSERT_TRUE(memchr(small, '\0', cap) != NULL);
        }

        TEST_ASSERT_EQUAL_CHAR('x', small[cap]);
    }
}
