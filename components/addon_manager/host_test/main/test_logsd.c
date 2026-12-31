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
 * @file test_logsd.c
 * @brief The `logger` and `sd` permissions' pure parts (2026-12-18): the
 *        logger name rule, an add-on's name table and write rate; the sd
 *        file name rule, what a write is admitted for, the quota and
 *        file-count accounting, and the manifest's sd_kb.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"

#define MB (1024ull * 1024ull)

/* ---- logger ------------------------------------------------------------ */

void test_logger_names(void)
{
    char long31[32];
    char long32[33];

    memset(long31, 'a', 31);
    long31[31] = '\0';
    memset(long32, 'a', 32);
    long32[32] = '\0';

    TEST_ASSERT_TRUE(addon_logger_name_ok("heap_free"));
    TEST_ASSERT_TRUE(addon_logger_name_ok("a"));
    TEST_ASSERT_TRUE(addon_logger_name_ok("0_9_z"));
    TEST_ASSERT_TRUE(addon_logger_name_ok(long31));
    TEST_ASSERT_FALSE(addon_logger_name_ok(long32));
    TEST_ASSERT_FALSE(addon_logger_name_ok(""));
    TEST_ASSERT_FALSE(addon_logger_name_ok(NULL));
    TEST_ASSERT_FALSE(addon_logger_name_ok("Heap"));
    TEST_ASSERT_FALSE(addon_logger_name_ok("heap-free"));
    TEST_ASSERT_FALSE(addon_logger_name_ok("heap.free"));
    TEST_ASSERT_FALSE(addon_logger_name_ok("heap free"));
    TEST_ASSERT_FALSE(addon_logger_name_ok("h\xc3\xa9"));
}

void test_logger_name_table(void)
{
    static addon_logger_t l;
    char name[16];

    memset(&l, 0, sizeof(l));

    /* 16 names, written once each and again: the same name is no new one */
    for (int i = 0; i < ADDON_LOGGER_NAMES_MAX; i++)
    {
        snprintf(name, sizeof(name), "n%d", i);
        l.window_ms = 0;                /* the rate is not what is tested */
        TEST_ASSERT_EQUAL(ADDON_LOGGER_OK, addon_logger_admit(&l, name, 1000));
    }

    TEST_ASSERT_EQUAL(16, l.n);
    l.window_ms = 0;
    TEST_ASSERT_EQUAL(ADDON_LOGGER_OK, addon_logger_admit(&l, "n0", 2000));
    TEST_ASSERT_EQUAL(16, l.n);

    /* the 17th: refused, not remembered, no write counted */
    uint8_t in_window = l.in_window;

    TEST_ASSERT_EQUAL(ADDON_LOGGER_NAMES, addon_logger_admit(&l, "n16", 2000));
    TEST_ASSERT_EQUAL(16, l.n);
    TEST_ASSERT_EQUAL(in_window, l.in_window);
    TEST_ASSERT_EQUAL(ADDON_LOGGER_NAMES, addon_logger_admit(&l, "n16", 2000));
    TEST_ASSERT_EQUAL(ADDON_LOGGER_OK, addon_logger_admit(&l, "n15", 2000));

    TEST_ASSERT_EQUAL_STRING("names", addon_logger_reason(ADDON_LOGGER_NAMES));
    TEST_ASSERT_EQUAL_STRING("rate", addon_logger_reason(ADDON_LOGGER_RATE));
    TEST_ASSERT_EQUAL_STRING("", addon_logger_reason(ADDON_LOGGER_OK));
}

void test_logger_rate(void)
{
    static addon_logger_t l;

    memset(&l, 0, sizeof(l));

    /* 20 writes in a 10 s window, the 21st refused, until the window ends */
    for (int i = 0; i < ADDON_LOGGER_RATE_MAX; i++)
    {
        TEST_ASSERT_EQUAL(ADDON_LOGGER_OK,
                          addon_logger_admit(&l, "a", 5000 + i));
    }

    TEST_ASSERT_EQUAL(ADDON_LOGGER_RATE, addon_logger_admit(&l, "a", 5100));
    TEST_ASSERT_EQUAL(ADDON_LOGGER_RATE, addon_logger_admit(&l, "a", 14999));

    /* a refusal for the rate takes no name: the table keeps one */
    TEST_ASSERT_EQUAL(ADDON_LOGGER_RATE, addon_logger_admit(&l, "b", 14999));
    TEST_ASSERT_EQUAL(1, l.n);

    /* 10 s after the window began (5000): a new window of 20 */
    for (int i = 0; i < ADDON_LOGGER_RATE_MAX; i++)
    {
        TEST_ASSERT_EQUAL(ADDON_LOGGER_OK,
                          addon_logger_admit(&l, "b", 15000 + i));
    }

    TEST_ASSERT_EQUAL(ADDON_LOGGER_RATE, addon_logger_admit(&l, "b", 15100));
    TEST_ASSERT_EQUAL(2, l.n);

    /* a clock that goes back starts a window again; a start at 0 works */
    TEST_ASSERT_EQUAL(ADDON_LOGGER_OK, addon_logger_admit(&l, "a", 100));
    memset(&l, 0, sizeof(l));
    TEST_ASSERT_EQUAL(ADDON_LOGGER_OK, addon_logger_admit(&l, "a", 0));
    TEST_ASSERT_EQUAL(1, l.in_window);
}

/* ---- sd ---------------------------------------------------------------- */

void test_sd_names(void)
{
    char long31[32];
    char long32[33];

    memset(long31, 'x', 31);
    long31[31] = '\0';
    memset(long32, 'x', 32);
    long32[32] = '\0';

    TEST_ASSERT_TRUE(addon_sd_name_ok("heap.txt"));
    TEST_ASSERT_TRUE(addon_sd_name_ok("A-b_c.1"));
    TEST_ASSERT_TRUE(addon_sd_name_ok("x"));
    TEST_ASSERT_TRUE(addon_sd_name_ok("a.tmpx"));
    TEST_ASSERT_TRUE(addon_sd_name_ok(long31));
    TEST_ASSERT_FALSE(addon_sd_name_ok(long32));
    TEST_ASSERT_FALSE(addon_sd_name_ok(""));
    TEST_ASSERT_FALSE(addon_sd_name_ok(NULL));
    TEST_ASSERT_FALSE(addon_sd_name_ok(".hidden"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("."));
    TEST_ASSERT_FALSE(addon_sd_name_ok(".."));
    TEST_ASSERT_FALSE(addon_sd_name_ok("../x"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("a/b"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("a\\b"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("a b"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("a:b"));
    TEST_ASSERT_FALSE(addon_sd_name_ok("heap.tmp"));    /* the temp file */
    TEST_ASSERT_FALSE(addon_sd_name_ok(".tmp"));
}

void test_sd_admit(void)
{
    addon_sd_acct_t a = { .scanned = true, .used = 0, .files = 0 };
    const uint64_t roomy = 8 * 1024 * MB;

    /* the plain cases */
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, false, 0, 100, 100, roomy));
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, false, 0, 16384, 16384, roomy));

    /* one call: 16384 bytes at most */
    TEST_ASSERT_EQUAL_STRING("too_big",
        addon_sd_admit(&a, 64, false, 0, 16385, 16385, roomy));
    TEST_ASSERT_EQUAL_STRING("too_big",
        addon_sd_admit(&a, 64, true, 100, 20000, 19900, roomy));

    /* the card: under 64 MB free, nothing is written */
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, false, 0, 1, 1, 64 * MB));
    TEST_ASSERT_EQUAL_STRING("card_full",
        addon_sd_admit(&a, 64, false, 0, 1, 1, 64 * MB - 1));
    TEST_ASSERT_EQUAL_STRING("card_full",
        addon_sd_admit(&a, 64, false, 0, 1, 1, 0));

    /* files: the 33rd refused, a file that is there still written */
    a.files = 31;
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, false, 0, 1, 1, roomy));
    a.files = 32;
    TEST_ASSERT_EQUAL_STRING("files",
        addon_sd_admit(&a, 64, false, 0, 1, 1, roomy));
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, true, 10, 11, 1, roomy));

    /* the quota: exactly full is allowed, one byte more is not */
    a.files = 1;
    a.used = 64 * 1024 - 100;
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, false, 0, 100, 100, roomy));
    TEST_ASSERT_EQUAL_STRING("quota",
        addon_sd_admit(&a, 64, false, 0, 101, 101, roomy));

    /* a replace counts the file's old size out */
    a.used = 64 * 1024;
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, true, 5000, 5000, 5000, roomy));
    TEST_ASSERT_EQUAL_STRING("quota",
        addon_sd_admit(&a, 64, true, 5000, 5001, 5001, roomy));
    TEST_ASSERT_NULL(addon_sd_admit(&a, 64, true, 5000, 10, 10, roomy));

    /* an append is the old size and more */
    TEST_ASSERT_EQUAL_STRING("quota",
        addon_sd_admit(&a, 64, true, 5000, 5100, 100, roomy));

    /* the order: too_big, card_full, files, quota */
    a.files = 32;
    a.used = 64 * 1024;
    TEST_ASSERT_EQUAL_STRING("too_big",
        addon_sd_admit(&a, 64, false, 0, 20000, 20000, 0));
    TEST_ASSERT_EQUAL_STRING("card_full",
        addon_sd_admit(&a, 64, false, 0, 1, 1, 0));
    TEST_ASSERT_EQUAL_STRING("files",
        addon_sd_admit(&a, 64, false, 0, 1, 1, roomy));

    /* the largest quota: 65536 KB = 64 MB */
    a.files = 0;
    a.used = 64 * 1024 * 1024 - 1;
    TEST_ASSERT_NULL(addon_sd_admit(&a, 65536, false, 0, 1, 1, roomy));
    TEST_ASSERT_EQUAL_STRING("quota",
        addon_sd_admit(&a, 65536, false, 0, 2, 2, roomy));
}

void test_sd_accounting(void)
{
    addon_sd_acct_t a = { .scanned = true };

    TEST_ASSERT_EQUAL(1024 * 1024, addon_sd_free(&a, 1024));

    addon_sd_account_set(&a, false, 0, 300);        /* a new file */
    TEST_ASSERT_EQUAL(1, a.files);
    TEST_ASSERT_EQUAL(300, a.used);
    addon_sd_account_set(&a, true, 300, 500);       /* it grows */
    TEST_ASSERT_EQUAL(1, a.files);
    TEST_ASSERT_EQUAL(500, a.used);
    addon_sd_account_set(&a, false, 0, 100);        /* a second */
    TEST_ASSERT_EQUAL(2, a.files);
    TEST_ASSERT_EQUAL(600, a.used);
    addon_sd_account_set(&a, true, 500, 20);        /* the first shrinks */
    TEST_ASSERT_EQUAL(2, a.files);
    TEST_ASSERT_EQUAL(120, a.used);
    TEST_ASSERT_EQUAL(1024 * 1024 - 120, addon_sd_free(&a, 1024));

    addon_sd_account_remove(&a, 100);
    TEST_ASSERT_EQUAL(1, a.files);
    TEST_ASSERT_EQUAL(20, a.used);
    addon_sd_account_remove(&a, 20);
    TEST_ASSERT_EQUAL(0, a.files);
    TEST_ASSERT_EQUAL(0, a.used);

    /* never below zero */
    addon_sd_account_remove(&a, 50);
    TEST_ASSERT_EQUAL(0, a.files);
    TEST_ASSERT_EQUAL(0, a.used);

    /* over the quota (a smaller quota than the files hold): nothing free */
    a.used = 5000;
    TEST_ASSERT_EQUAL(0, addon_sd_free(&a, 4));
    a.used = 4096;
    TEST_ASSERT_EQUAL(0, addon_sd_free(&a, 4));
    a.used = 4095;
    TEST_ASSERT_EQUAL(1, addon_sd_free(&a, 4));

    /* the file count stops at the byte's end */
    a.files = 255;
    addon_sd_account_set(&a, false, 0, 1);
    TEST_ASSERT_EQUAL(255, a.files);
}

static esp_err_t parse_sd(const char *resources, addon_manifest_t *m,
                          char *err, size_t err_len)
{
    char json[160];

    snprintf(json, sizeof(json),
             "{\"id\":\"a\",\"version\":\"1\",\"permissions\":[\"sd\"],"
             "\"resources\":%s}", resources);
    return addon_manifest_parse(json, strlen(json), m, err, err_len);
}

void test_sd_manifest_quota(void)
{
    static addon_manifest_t m;
    char err[80];
    static const char *const SENTENCE =
        "sd_kb must be a whole number from 1 to 65536";
    static const char *const BAD[] =
    {
        "{\"sd_kb\":0}", "{\"sd_kb\":65537}", "{\"sd_kb\":-5}",
        "{\"sd_kb\":1.5}", "{\"sd_kb\":\"big\"}", "{\"sd_kb\":true}",
        "{\"sd_kb\":null}", "{\"sd_kb\":1e999}", "{\"sd_kb\":[1]}",
    };

    TEST_ASSERT_EQUAL(ESP_OK, parse_sd("{}", &m, err, sizeof(err)));
    TEST_ASSERT_EQUAL(ADDON_PERM_SD, m.perms.bits);
    TEST_ASSERT_EQUAL(1024, m.sd_kb);

    TEST_ASSERT_EQUAL(ESP_OK, parse_sd("{\"sd_kb\":64}", &m, err, sizeof(err)));
    TEST_ASSERT_EQUAL(64, m.sd_kb);
    TEST_ASSERT_EQUAL(ESP_OK, parse_sd("{\"sd_kb\":1}", &m, err, sizeof(err)));
    TEST_ASSERT_EQUAL(1, m.sd_kb);
    TEST_ASSERT_EQUAL(ESP_OK, parse_sd("{\"sd_kb\":65536,\"psram_kb\":32}", &m,
                                       err, sizeof(err)));
    TEST_ASSERT_EQUAL(65536, m.sd_kb);
    TEST_ASSERT_EQUAL(32, m.psram_kb);

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(ESP_ERR_INVALID_ARG,
                                  parse_sd(BAD[i], &m, err, sizeof(err)),
                                  BAD[i]);
        TEST_ASSERT_EQUAL_STRING_MESSAGE(SENTENCE, err, BAD[i]);
    }

    /* the quota is its own key: psram_kb keeps its own sentence */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      parse_sd("{\"psram_kb\":2048}", &m, err, sizeof(err)));
    TEST_ASSERT_EQUAL_STRING("psram_kb must be a whole number from 16 to 1024",
                             err);
}

void test_logger_sd_permission_names(void)
{
    addon_perms_t p;
    char name[24];

    memset(&p, 0, sizeof(p));
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "logger"));
    TEST_ASSERT_EQUAL(ADDON_PERM_OK, addon_perm_add(&p, "sd"));
    TEST_ASSERT_EQUAL(ADDON_PERM_LOGGER | ADDON_PERM_SD, p.bits);
    TEST_ASSERT_TRUE(addon_perm_name(&p, 0, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("logger", name);
    TEST_ASSERT_TRUE(addon_perm_name(&p, 1, name, sizeof(name)));
    TEST_ASSERT_EQUAL_STRING("sd", name);
    TEST_ASSERT_FALSE(addon_perm_name(&p, 2, name, sizeof(name)));

    /* near misses fail closed */
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "Logger"));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "sd.card"));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "logger.write"));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, "SD"));
    TEST_ASSERT_EQUAL(ADDON_PERM_UNKNOWN, addon_perm_add(&p, ""));
}

/* 2026-12-30: the folder an uninstall with settings=delete removes */
void test_sd_folder_path(void)
{
    char out[40];
    char tiny[12];

    TEST_ASSERT_TRUE(addon_sd_folder_path("meshtastic", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("/sd/addons/meshtastic", out);

    /* never "/sd/addons" itself, never a path out of it */
    out[0] = 'x';
    out[1] = '\0';
    TEST_ASSERT_FALSE(addon_sd_folder_path("", out, sizeof(out)));
    TEST_ASSERT_FALSE(addon_sd_folder_path(NULL, out, sizeof(out)));
    TEST_ASSERT_FALSE(addon_sd_folder_path("..", out, sizeof(out)));
    TEST_ASSERT_FALSE(addon_sd_folder_path("a/b", out, sizeof(out)));
    TEST_ASSERT_FALSE(addon_sd_folder_path("../x", out, sizeof(out)));
    TEST_ASSERT_FALSE(addon_sd_folder_path("A_b", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("x", out);                 /* untouched */

    /* a buffer too small gives no path */
    TEST_ASSERT_FALSE(addon_sd_folder_path("meshtastic", tiny, sizeof(tiny)));
    TEST_ASSERT_TRUE(addon_sd_folder_path("ab", out, 14));
    TEST_ASSERT_FALSE(addon_sd_folder_path("ab", out, 13));
}
