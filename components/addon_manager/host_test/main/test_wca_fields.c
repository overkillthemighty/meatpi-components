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
 * @file test_wca_fields.c
 * @brief The .wca reader's raw header fields (2026-12-29): a name field
 *        of 100 bytes with no NUL, a NUL inside the name field, and the
 *        size field's forms (not octal, too many digits, GNU base-256),
 *        each with the exact sentence; the sentences the install route
 *        adds (the put-back failure, the sizes).
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_wca.h"

#define S_ARCHIVE "the package is not a .wca file (a tar archive in ustar format)"
#define UI_CAP 4096

static uint8_t s_pkg[4096];
static size_t s_n;

/* one entry: a header with the name and size fields as given (raw bytes),
   a good magic and checksum, and @p data_len bytes of data */
static void entry(const uint8_t *name100, const char *size12, size_t data_len)
{
    uint8_t *h = s_pkg + s_n;
    uint32_t sum = 0;

    memset(h, 0, 512);
    memcpy(h, name100, 100);
    memcpy(h + 100, "0000644", 8);
    memcpy(h + 124, size12, 12);
    h[156] = '0';
    memcpy(h + 257, "ustar\0" "00", 8);
    memset(h + 148, ' ', 8);

    for (size_t i = 0; i < 512; i++)
    {
        sum += h[i];
    }

    snprintf((char *)h + 148, 8, "%06o", (unsigned)sum);
    h[155] = ' ';
    memset(h + 512, 'a', data_len);
    s_n += 512 + (data_len + 511) / 512 * 512;
}

static void named(const char *text, const char *size12, size_t data_len)
{
    uint8_t name[100] = { 0 };

    memcpy(name, text, strlen(text));
    entry(name, size12, data_len);
}

static const char *feed_all(void)
{
    addon_wca_t *w = calloc(1, sizeof(*w));
    const char *r;

    addon_wca_init(w, UI_CAP);
    r = addon_wca_feed(w, s_pkg, s_n, NULL, NULL);

    if (r == NULL)
    {
        r = addon_wca_finish(w);
    }

    static char kept[ADDON_WCA_MSG_LEN];

    snprintf(kept, sizeof(kept), "%s", (r != NULL) ? r : "");
    free(w);
    return (kept[0] != '\0') ? kept : NULL;
}

void test_wca_fields_name_of_100_bytes(void)
{
    uint8_t name[100];

    /* 100 bytes, no NUL: never a file an add-on can have (shown cut to 31) */
    memset(name, 'a', sizeof(name));
    s_n = 0;
    entry(name, "00000000012", 10);
    TEST_ASSERT_EQUAL_STRING(
        "the package holds a file an add-on cannot have: "
        "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa (allowed: manifest.json, ui.json and "
        ".be files)", feed_all());

    /* manifest.json followed by 87 more bytes and no NUL is not manifest.json */
    memset(name, 'x', sizeof(name));
    memcpy(name, "manifest.json", 13);
    s_n = 0;
    entry(name, "00000000012", 10);
    TEST_ASSERT_EQUAL_STRING(
        "the package holds a file an add-on cannot have: "
        "manifest.jsonxxxxxxxxxxxxxxxxxx (allowed: manifest.json, ui.json and "
        ".be files)", feed_all());

    /* 97 characters and ".be" at the end: too long, cut, refused */
    memset(name, 'a', sizeof(name));
    memcpy(name + 97, ".be", 3);
    s_n = 0;
    named("manifest.json", "00000000012", 10);
    entry(name, "00000000012", 10);
    TEST_ASSERT_NOT_NULL(strstr(feed_all(), "a file an add-on cannot have"));
}

void test_wca_fields_nul_in_the_name(void)
{
    uint8_t name[100] = { 0 };

    /* the name is what comes before the NUL: "/../y" after it is not read */
    memcpy(name, "manifest.json\0/../y", 19);
    s_n = 0;
    entry(name, "00000000012", 10);
    TEST_ASSERT_NULL(feed_all());

    memset(name, 0, sizeof(name));
    memcpy(name, "x.be\0/../y", 10);
    s_n = 0;
    named("manifest.json", "00000000012", 10);
    entry(name, "00000000012", 10);
    TEST_ASSERT_NULL(feed_all());

    /* a '/' before the NUL still counts */
    memset(name, 0, sizeof(name));
    memcpy(name, "a/x.be", 6);
    s_n = 0;
    named("manifest.json", "00000000012", 10);
    entry(name, "00000000012", 10);
    TEST_ASSERT_EQUAL_STRING(
        "the package's files must sit at its top level, without folders",
        feed_all());
}

void test_wca_fields_size_forms(void)
{
    /* not octal: an 8 or 9, a letter, a stray byte after the digits */
    const char *bad[] = { "00000000018", "0000000001a", "0000000012\x01",
                          "           ", "            " };

    for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++)
    {
        char field[12];

        memcpy(field, bad[i], 11);
        field[11] = (i == 4) ? ' ' : '\0';
        s_n = 0;
        named("manifest.json", field, 10);
        TEST_ASSERT_EQUAL_STRING(S_ARCHIVE, feed_all());
    }

    /* eleven digits that pass 4 GiB (8 GiB here) */
    s_n = 0;
    named("manifest.json", "77777777777", 10);
    TEST_ASSERT_EQUAL_STRING(S_ARCHIVE, feed_all());

    /* a 12th digit instead of the NUL: read as 12 digits; its value is 10,
       so it is a good size (a long field with no end byte is legal tar) */
    s_n = 0;
    named("manifest.json", "000000000012", 10);
    TEST_ASSERT_NULL(feed_all());

    /* 12 digits over 4 GiB: refused the same */
    s_n = 0;
    named("manifest.json", "777777777777", 10);
    TEST_ASSERT_EQUAL_STRING(S_ARCHIVE, feed_all());

    /* GNU base-256 (high bit of the first byte): not understood, refused */
    char b256[12] = { 0 };

    b256[0] = (char)0x80;
    b256[11] = 10;
    s_n = 0;
    named("manifest.json", b256, 10);
    TEST_ASSERT_EQUAL_STRING(S_ARCHIVE, feed_all());
}

void test_wca_fields_install_sentences(void)
{
    TEST_ASSERT_EQUAL_STRING(
        "the add-on's folder could not be put back: restart the WiCAN to "
        "restore it", ADDON_WCA_ERR_PUTBACK);
    TEST_ASSERT_EQUAL_STRING(
        "the add-on could not be put in place: nothing was changed",
        ADDON_WCA_ERR_SWAP);
    /* the sum, the 32 files' data padding and the record */
    TEST_ASSERT_EQUAL_UINT(ADDON_WCA_RAW,
                           ADDON_SRC_MAX + 64 * 1024 + ADDON_MANIFEST_MAX +
                           33 * 512 + 1024 + 32 * 511);
    TEST_ASSERT_EQUAL_UINT(200, ADDON_WCA_MAX / 1024);
    TEST_ASSERT_TRUE(ADDON_WCA_MAX >= ADDON_WCA_RAW);
    TEST_ASSERT_EQUAL_STRING(ADDON_ROOT "/.inst", ADDON_INST_DIR);
    TEST_ASSERT_EQUAL_STRING(".old_", ADDON_OLD_PREFIX);
}
