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
 * @file test_install_buffer.c
 * @brief The pure parts of the install from a buffer (2026-12-30): the
 *        manifest's `firmware` field with a pre-release, and the check of the
 *        package's id, version and permissions against a release list, which
 *        runs when manifest.json is read and before any other file of the
 *        package is written. (The staging and the swap need a file system:
 *        they are checked on the device.)
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_wca.h"

#define S_PERMS "the package asks for other permissions than the release list says"

/* ---- the firmware field ------------------------------------------------ */

static void fw(addon_wca_err_t want, const char *field, const char *running)
{
    char msg[96];

    snprintf(msg, sizeof(msg), "%s on %s", field, running);
    TEST_ASSERT_EQUAL_MESSAGE(want, addon_wca_firmware_ok(field, running), msg);
}

void test_install_firmware_prerelease_beta(void)
{
    const char *f = ">=6.0.0-beta.1929";

    fw(ADDON_WCA_E_FW_NEEDS, f, "6.0.0-beta.1928");
    fw(ADDON_WCA_OK, f, "6.0.0-beta.1929");
    fw(ADDON_WCA_OK, f, "6.0.0-beta.1930");
    fw(ADDON_WCA_OK, f, "6.0.0");                /* a release beats its beta   */
    fw(ADDON_WCA_OK, f, "6.0.1");
    fw(ADDON_WCA_OK, f, "6.1.0-alfa.1");         /* numbers first              */
    fw(ADDON_WCA_E_FW_NEEDS, f, "5.9.9");
    fw(ADDON_WCA_E_FW_NEEDS, f, "5.9.9-beta.99999");
    fw(ADDON_WCA_E_FW_NEEDS, f, "6.0.0-alfa.99999");   /* alfa below beta      */
    fw(ADDON_WCA_OK, f, "6.0.0-beta.1929-3-gabc1234-dirty");
    fw(ADDON_WCA_E_FW_NEEDS, f, "6.0.0-beta.1928-3-gabc1234");
    fw(ADDON_WCA_OK, f, "6.0.0-beta.10000");     /* N is a number, not text    */
}

void test_install_firmware_prerelease_alfa(void)
{
    const char *f = ">=6.0.0-alfa.5";

    fw(ADDON_WCA_E_FW_NEEDS, f, "6.0.0-alfa.4");
    fw(ADDON_WCA_OK, f, "6.0.0-alfa.5");
    fw(ADDON_WCA_OK, f, "6.0.0-alfa.6");
    fw(ADDON_WCA_OK, f, "6.0.0-beta.1");         /* beta above alfa            */
    fw(ADDON_WCA_OK, f, "6.0.0");
    fw(ADDON_WCA_E_FW_NEEDS, f, "5.9.9");
    fw(ADDON_WCA_OK, ">=6.0.0-alfa.0", "6.0.0-alfa.0");
    fw(ADDON_WCA_OK, ">=6.0.0-beta.1", "6.0.0-beta.1");
    fw(ADDON_WCA_E_FW_NEEDS, ">=6.0.0-beta.1", "6.0.0-alfa.1");
}

void test_install_firmware_plain_form_is_as_before(void)
{
    /* `>=X.Y.Z` alone: any build of X.Y.Z will do, a beta of it too */
    fw(ADDON_WCA_OK, ">=6.0.0", "6.0.0-beta.1928");
    fw(ADDON_WCA_OK, ">=6.0.0", "6.0.0-alfa.1");
    fw(ADDON_WCA_OK, ">=6.0.0", "6.0.0");
    fw(ADDON_WCA_E_FW_NEEDS, ">=6.0.1", "6.0.0");
    fw(ADDON_WCA_OK, "", "6.0.0-beta.1");
    fw(ADDON_WCA_OK, NULL, "6.0.0-beta.1");
    /* a running version that does not parse is 0.0.0 */
    fw(ADDON_WCA_E_FW_NEEDS, ">=6.0.0-beta.1", "dev");
    fw(ADDON_WCA_E_FW_NEEDS, ">=6.0.0-beta.1", NULL);
    fw(ADDON_WCA_OK, ">=0.0.0-alfa.1", "0.0.0");
}

void test_install_firmware_prerelease_forms_refused(void)
{
    static const char *const BAD[] =
    {
        ">=6.0.0-beta", ">=6.0.0-beta.", ">=6.0.0-beta.x", ">=6.0.0-rc.1",
        ">=6.0.0-alpha.1", ">=6.0.0-Beta.1", ">=6.0.0-beta.1.2",
        ">=6.0.0-beta.1 ", ">=6.0.0-beta.1-dirty", ">=6.0.0-", ">=6.0.0-alfa.1x",
        ">=6.0.0-beta.1234567", ">=6.0.0-beta.-1", ">=6.0.0+beta.1",
        ">=6.0-beta.1", "6.0.0-beta.1", ">6.0.0-beta.1",
    };

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        fw(ADDON_WCA_E_FW_FORM, BAD[i], "6.0.0-beta.1928");
    }

    /* the refusal sentences did not change */
    char buf[128];

    TEST_ASSERT_EQUAL_STRING("the manifest's firmware must be empty or >=X.Y.Z",
                             addon_wca_text(ADDON_WCA_E_FW_FORM, ">=6.0.0-beta",
                                            "6.0.0", buf, sizeof(buf)));
    TEST_ASSERT_EQUAL_STRING(
        "this add-on needs firmware >=6.0.0-beta.1929; this unit runs "
        "6.0.0-beta.1928",
        addon_wca_text(ADDON_WCA_E_FW_NEEDS, ">=6.0.0-beta.1929",
                       "6.0.0-beta.1928", buf, sizeof(buf)));
}

/* ---- the release list's id, version and permissions ---------------------- */

static addon_manifest_t manifest(const char *json)
{
    addon_manifest_t m;
    char why[96];

    TEST_ASSERT_EQUAL_MESSAGE(ESP_OK,
                              addon_manifest_parse(json, strlen(json), &m, why,
                                                   sizeof(why)), why);
    return m;
}

#define MAN "{\"id\":\"meshtastic\",\"version\":\"0.1.5\",\"firmware\":" \
            "\">=6.0.0-beta.1928\",\"permissions\":[\"serial\",\"publish\"," \
            "\"store\",\"values.read\"]}"

static addon_perms_t perms(const char *const *names, size_t n)
{
    addon_perms_t p;
    char why[96];

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(names, n, &p, why,
                                                        sizeof(why)));
    return p;
}

void test_install_want_check_matches(void)
{
    addon_manifest_t m = manifest(MAN);
    const char *const names[] = { "values.read", "store", "publish", "serial" };
    addon_perms_t p = perms(names, 4);
    addon_install_opts_t o = { "meshtastic", "0.1.5", &p, "addon_update", false, NULL };
    char buf[192];

    TEST_ASSERT_NULL(addon_wca_want_check(&m, &o, buf, sizeof(buf)));
    TEST_ASSERT_NULL(addon_wca_want_check(&m, NULL, buf, sizeof(buf)));

    addon_install_opts_t none = { NULL, NULL, NULL, NULL, false, NULL };

    TEST_ASSERT_NULL(addon_wca_want_check(&m, &none, buf, sizeof(buf)));

    addon_install_opts_t only_id = { "meshtastic", NULL, NULL, NULL, false, NULL };

    TEST_ASSERT_NULL(addon_wca_want_check(&m, &only_id, buf, sizeof(buf)));
}

void test_install_want_check_refusals(void)
{
    addon_manifest_t m = manifest(MAN);
    const char *const names[] = { "values.read", "store", "publish", "serial" };
    addon_perms_t p = perms(names, 4);
    char buf[192];

    addon_install_opts_t other_ver = { "meshtastic", "0.1.4", &p, "x", false, NULL };

    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says meshtastic 0.1.4",
        addon_wca_want_check(&m, &other_ver, buf, sizeof(buf)));

    addon_install_opts_t other_id = { "ridgid", "0.1.5", &p, "x", false, NULL };

    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says ridgid 0.1.5",
        addon_wca_want_check(&m, &other_id, buf, sizeof(buf)));

    addon_install_opts_t ver_only = { NULL, "0.2.0", NULL, NULL, false, NULL };

    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says meshtastic 0.2.0",
        addon_wca_want_check(&m, &ver_only, buf, sizeof(buf)));

    /* the id and version are judged before the permissions */
    const char *const fewer[] = { "store" };
    addon_perms_t less = perms(fewer, 1);
    addon_install_opts_t both = { "meshtastic", "9", &less, "x", false, NULL };

    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says meshtastic 9",
        addon_wca_want_check(&m, &both, buf, sizeof(buf)));

    /* fewer or more permissions than the list says, either way */
    addon_install_opts_t fewer_o = { "meshtastic", "0.1.5", &less, "x", false, NULL };

    TEST_ASSERT_EQUAL_STRING(S_PERMS,
                             addon_wca_want_check(&m, &fewer_o, buf, sizeof(buf)));

    const char *const more[] = { "values.read", "store", "publish", "serial", "sd" };
    addon_perms_t extra = perms(more, 5);
    addon_install_opts_t more_o = { "meshtastic", "0.1.5", &extra, "x", false, NULL };

    TEST_ASSERT_EQUAL_STRING(S_PERMS,
                             addon_wca_want_check(&m, &more_o, buf, sizeof(buf)));

    /* the list gives none at all */
    addon_perms_t zero;

    memset(&zero, 0, sizeof(zero));

    addon_install_opts_t zero_o = { NULL, NULL, &zero, NULL, false, NULL };

    TEST_ASSERT_EQUAL_STRING(S_PERMS,
                             addon_wca_want_check(&m, &zero_o, buf, sizeof(buf)));
}

void test_install_want_check_perm_implications(void)
{
    /* ble.scan next to ble.state is the same grant as ble.scan */
    addon_manifest_t m = manifest("{\"id\":\"a\",\"version\":\"1\","
                                  "\"permissions\":[\"ble.scan\"]}");
    const char *const spelled[] = { "ble.state", "ble.scan" };
    addon_perms_t p = perms(spelled, 2);
    addon_install_opts_t o = { "a", "1", &p, NULL, false, NULL };
    char buf[192];

    TEST_ASSERT_NULL(addon_wca_want_check(&m, &o, buf, sizeof(buf)));

    /* serial:V:P is not `serial` */
    addon_manifest_t s = manifest("{\"id\":\"a\",\"version\":\"1\","
                                  "\"permissions\":[\"serial:1:2\"]}");
    const char *const any[] = { "serial" };
    addon_perms_t pa = perms(any, 1);
    addon_install_opts_t oa = { "a", "1", &pa, NULL, false, NULL };

    TEST_ASSERT_EQUAL_STRING(S_PERMS, addon_wca_want_check(&s, &oa, buf,
                                                           sizeof(buf)));
}

/* 2026-12-30: an update does not overwrite a version it did not start from */
void test_install_from_check(void)
{
    char buf[192];
    addon_install_opts_t none = { NULL, NULL, NULL, NULL, false, NULL };
    addon_install_opts_t from = { NULL, NULL, NULL, "addon_update", true, "0.1.4" };
    addon_install_opts_t fresh = { NULL, NULL, NULL, "addon_update", true, "" };

    /* no options, no want_from: nothing is checked */
    TEST_ASSERT_NULL(addon_wca_from_check(NULL, "0.9.9", buf, sizeof(buf)));
    TEST_ASSERT_NULL(addon_wca_from_check(&none, "0.9.9", buf, sizeof(buf)));

    /* the folder still holds the version the update started from */
    TEST_ASSERT_NULL(addon_wca_from_check(&from, "0.1.4", buf, sizeof(buf)));
    TEST_ASSERT_NULL(addon_wca_from_check(&fresh, "", buf, sizeof(buf)));

    /* a manual install put another version there */
    TEST_ASSERT_EQUAL_STRING(
        "the add-on changed while the update was fetched (it was 0.1.4, it is now 0.1.5)",
        addon_wca_from_check(&from, "0.1.5", buf, sizeof(buf)));

    /* an uninstall removed it */
    TEST_ASSERT_EQUAL_STRING(
        "the add-on changed while the update was fetched (it was 0.1.4, it is now none)",
        addon_wca_from_check(&from, "", buf, sizeof(buf)));

    /* a new install came where none was */
    TEST_ASSERT_EQUAL_STRING(
        "the add-on changed while the update was fetched (it was none, it is now 0.1.0)",
        addon_wca_from_check(&fresh, "0.1.0", buf, sizeof(buf)));

    /* a downgrade is a change too */
    TEST_ASSERT_NOT_NULL(addon_wca_from_check(&from, "0.1.3", buf, sizeof(buf)));
}

/* ---- before any other file of the package is written ----------------------- */

static uint8_t s_tar[16384];
static size_t s_len;

static void tar_add(const char *name, const char *data)
{
    uint8_t *h = s_tar + s_len;
    size_t size = strlen(data);
    uint32_t sum = 0;

    memset(h, 0, 512);
    snprintf((char *)h, 100, "%s", name);
    memcpy(h + 100, "0000644", 8);
    memcpy(h + 108, "0000000", 8);
    memcpy(h + 116, "0000000", 8);
    snprintf((char *)h + 124, 12, "%011o", (unsigned)size);
    memcpy(h + 136, "00000000000", 12);
    h[156] = '0';
    memcpy(h + 257, "ustar\0" "00", 8);
    memset(h + 148, ' ', 8);

    for (size_t i = 0; i < 512; i++)
    {
        sum += h[i];
    }

    snprintf((char *)h + 148, 8, "%06o", (unsigned)sum);
    h[155] = ' ';
    memcpy(h + 512, data, size);
    s_len += 512 + (size + 511) / 512 * 512;
}

typedef struct
{
    const addon_install_opts_t *opts;
    char     text[192];
    unsigned begun;
    unsigned ended;
} flow_t;

static const char *on_begin(void *ctx, const char *name, size_t size)
{
    (void)name;
    (void)size;
    ((flow_t *)ctx)->begun++;
    return NULL;
}

static const char *on_data(void *ctx, const uint8_t *d, size_t n)
{
    (void)ctx;
    (void)d;
    (void)n;
    return NULL;
}

static addon_wca_t s_w;

/* what addon_install.c does at the end of manifest.json */
static const char *on_end_manifest(void *ctx, const char *name)
{
    flow_t *f = ctx;
    addon_manifest_t m;
    char why[96];
    size_t len;

    f->ended++;

    if (strcmp(name, ADDON_WCA_MANIFEST) != 0)
    {
        return NULL;
    }

    const char *text = addon_wca_manifest(&s_w, &len);

    if (addon_manifest_parse(text, len, &m, why, sizeof(why)) != ESP_OK)
    {
        return "bad manifest";
    }

    return addon_wca_want_check(&m, f->opts, f->text, sizeof(f->text));
}

static const char *feed_all(flow_t *f)
{
    addon_wca_ops_t ops = { on_begin, on_data, on_end_manifest };
    const char *r = NULL;

    memset(f->text, 0, sizeof(f->text));
    f->begun = 0;
    f->ended = 0;
    addon_wca_init(&s_w, 4096);

    for (size_t at = 0; at < s_len && r == NULL; at += 1024)
    {
        size_t n = (s_len - at < 1024) ? s_len - at : 1024;

        r = addon_wca_feed(&s_w, s_tar + at, n, &ops, f);
    }

    return (r != NULL) ? r : addon_wca_finish(&s_w);
}

static void package(void)
{
    s_len = 0;
    memset(s_tar, 0, sizeof(s_tar));
    tar_add("manifest.json", MAN);
    tar_add("main.be", "print('hi')\n");
    tar_add("ui.json", "{}");
    s_len += 1024;
}

void test_install_want_mismatch_stops_at_the_manifest(void)
{
    flow_t f = { 0 };
    const char *const names[] = { "values.read", "store", "publish", "serial" };
    addon_perms_t p = perms(names, 4);
    addon_install_opts_t good = { "meshtastic", "0.1.5", &p, "addon_update", false, NULL };
    addon_install_opts_t bad_ver = { "meshtastic", "0.1.4", &p, "addon_update", false, NULL };
    addon_install_opts_t bad_id = { "other", "0.1.5", &p, "addon_update", false, NULL };
    const char *const fewer[] = { "store" };
    addon_perms_t less = perms(fewer, 1);
    addon_install_opts_t bad_perm = { "meshtastic", "0.1.5", &less, "x", false, NULL };

    package();

    f.opts = &good;
    TEST_ASSERT_NULL(feed_all(&f));
    TEST_ASSERT_EQUAL_UINT(3, f.begun);          /* every file was written */
    TEST_ASSERT_EQUAL_UINT(3, f.ended);

    f.opts = &bad_ver;
    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says meshtastic 0.1.4",
        feed_all(&f));
    TEST_ASSERT_EQUAL_UINT(1, f.begun);          /* manifest.json only     */
    TEST_ASSERT_EQUAL_UINT(1, f.ended);

    f.opts = &bad_id;
    TEST_ASSERT_EQUAL_STRING(
        "the package is meshtastic 0.1.5, the release list says other 0.1.5",
        feed_all(&f));
    TEST_ASSERT_EQUAL_UINT(1, f.begun);

    f.opts = &bad_perm;
    TEST_ASSERT_EQUAL_STRING(S_PERMS, feed_all(&f));
    TEST_ASSERT_EQUAL_UINT(1, f.begun);

    f.opts = NULL;                               /* the HTTP route: no wants */
    TEST_ASSERT_NULL(feed_all(&f));
    TEST_ASSERT_EQUAL_UINT(3, f.begun);
}

void test_install_firmware_ok_bare_version(void)
{
    /* 2026-12-30: the release list's min_fw, a bare version */
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("6.0.0", "6.0.0-beta.1928"));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("6.0.0", "6.0.0"));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("6.0.0", "6.1.0-alfa.1"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0.1", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0.0-beta.1929",
                                                "6.0.0-beta.1928"));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("6.0.0-beta.1928",
                                               "6.0.0-beta.1928-3-gabc1234"));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("6.0.0-beta.1928", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0.0-beta.1", "6.0.0-alfa.9"));
}

void test_install_firmware_ok_edges(void)
{
    TEST_ASSERT_TRUE(addon_manager_firmware_ok(NULL, "6.0.0"));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok(">=6.0.0", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0.0-rc.1", "6.0.0"));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok("6.0.0", NULL));
    TEST_ASSERT_TRUE(addon_manager_firmware_ok("0.0.0", NULL));
    TEST_ASSERT_FALSE(addon_manager_firmware_ok(
        "6.0.0-beta.1928xxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxxx", "9.9.9"));
}
