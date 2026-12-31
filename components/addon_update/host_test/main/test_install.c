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
 * @file test_install.c
 * @brief The install request's pure half (2026-12-30): what a request is
 *        about (the offered release, a named one, `already`, every refusal
 *        with its code and HTTP status), the permission confirm, the memory
 *        rules of the download at their bounds, the digest check, which
 *        failures are asked again, how addon_manager's refusal is named, and
 *        every sentence the route sends.
 */
#include <stdio.h>
#include <string.h>

#include "addon_wca.h"
#include "test_fixture.h"

static adu_plan_t s_plan;

static const adu_plan_t *plan(const char *id, const char *version, const char *installed,
                              uint8_t channel, const char *running, bool downgrade)
{
    adu_install_resolve(&g_list, id, version, installed, channel, running,
                        addon_manager_firmware_ok, downgrade, &s_plan);
    return &s_plan;
}

static void expect_refused(const adu_plan_t *p, int http, const char *code)
{
    TEST_ASSERT_FALSE_MESSAGE(p->ok, code);
    TEST_ASSERT_FALSE(p->already);
    TEST_ASSERT_NULL(p->rel);
    TEST_ASSERT_EQUAL_MESSAGE(http, p->http, code);
    TEST_ASSERT_EQUAL_STRING(code, p->code);
    TEST_ASSERT_EQUAL_MESSAGE(http, adu_code_status(code), code);
}

static void load(const char *releases)
{
    static char doc[16384];

    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\","
             "\"addons\":[{\"id\":\"a\",\"releases\":[%s]},"
             "{\"id\":\"b\",\"releases\":[%s]}]}", releases,
             REL("1.0.0", "stable", "6.0.0", "false", NO_PERMS, ""));
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
}

#define R(ver, ch, minfw) REL(ver, ch, minfw, "false", NO_PERMS, "")
#define RY(ver, ch, minfw) REL(ver, ch, minfw, "true", NO_PERMS, ",\"yank_reason\":\"bad\"")

void test_install_resolve_offered(void)
{
    load(R("0.1.6-alfa.1", "alfa", "6.0.0") "," R("0.1.5", "stable", "6.0.0") ","
         R("0.1.4", "stable", "6.0.0"));

    /* no version: the offered release (newest visible, newer than installed) */
    const adu_plan_t *p = plan("a", NULL, "0.1.4", ADU_CH_STABLE, "6.0.0", false);

    TEST_ASSERT_TRUE(p->ok);
    TEST_ASSERT_FALSE(p->already);
    TEST_ASSERT_EQUAL(200, p->http);
    TEST_ASSERT_EQUAL_STRING("", p->code);
    TEST_ASSERT_EQUAL_STRING("0.1.5", p->rel->version);
    p = plan("a", "", "0.1.4", ADU_CH_ALFA, "6.0.0", false);     /* "" is no version */
    TEST_ASSERT_EQUAL_STRING("0.1.6-alfa.1", p->rel->version);
    p = plan("a", NULL, "not-a-version", ADU_CH_STABLE, "6.0.0", false);
    TEST_ASSERT_TRUE(p->ok);                                     /* offered anyway */
    TEST_ASSERT_EQUAL_STRING("0.1.5", p->rel->version);

    /* nothing newer: up_to_date; allow_downgrade never makes it an offer */
    expect_refused(plan("a", NULL, "0.1.5", ADU_CH_STABLE, "6.0.0", false), 409, "up_to_date");
    expect_refused(plan("a", NULL, "0.1.5", ADU_CH_STABLE, "6.0.0", true), 409, "up_to_date");
    expect_refused(plan("a", NULL, "0.2.0", ADU_CH_STABLE, "6.0.0", false), 409, "up_to_date");
}

void test_install_resolve_needs_firmware(void)
{
    load(R("0.2.0", "stable", "6.1.0") "," R("0.1.5", "stable", "6.0.0") ","
         R("0.1.4", "stable", "6.0.0"));

    /* the offer is the newest the firmware allows */
    TEST_ASSERT_EQUAL_STRING(
        "0.1.5", plan("a", NULL, "0.1.4", ADU_CH_STABLE, "6.0.0", false)->rel->version);

    /* only newer ones the firmware is too old for: needs_firmware + needs_fw */
    const adu_plan_t *p = plan("a", NULL, "0.1.5", ADU_CH_STABLE, "6.0.0", false);

    expect_refused(p, 409, "needs_firmware");
    TEST_ASSERT_EQUAL_STRING("6.1.0", p->needs_fw);

    /* a named release too new for the firmware: the same, with its min_fw */
    p = plan("a", "0.2.0", "0.1.4", ADU_CH_STABLE, "6.0.0", false);
    expect_refused(p, 409, "needs_firmware");
    TEST_ASSERT_EQUAL_STRING("6.1.0", p->needs_fw);
    TEST_ASSERT_TRUE(plan("a", "0.2.0", "0.1.4", ADU_CH_STABLE, "6.1.0", false)->ok);

    /* a rollback target is held to the firmware too */
    load(R("0.1.5", "stable", "6.0.0") "," R("0.1.4", "stable", "6.2.0"));
    expect_refused(plan("a", "0.1.4", "0.1.5", ADU_CH_STABLE, "6.0.0", true), 409,
                   "needs_firmware");
}

void test_install_resolve_named(void)
{
    load(R("0.1.6-alfa.1", "alfa", "6.0.0") "," R("0.1.6-beta.1", "beta", "6.0.0") ","
         R("0.1.5", "stable", "6.0.0") "," RY("0.1.4", "stable", "6.0.0") ","
         R("0.1.3", "stable", "6.0.0"));

    /* a named release newer than the installed one, not the newest */
    const adu_plan_t *p = plan("a", "0.1.5", "0.1.3", ADU_CH_ALFA, "6.0.0", false);

    TEST_ASSERT_TRUE(p->ok);
    TEST_ASSERT_EQUAL_STRING("0.1.5", p->rel->version);
    p = plan("a", "0.1.6-alfa.1", "0.1.5", ADU_CH_ALFA, "6.0.0", false);
    TEST_ASSERT_EQUAL_STRING("0.1.6-alfa.1", p->rel->version);

    /* a release the list does not have; one not on the channel; a withdrawn one */
    expect_refused(plan("a", "9.9.9", "0.1.3", ADU_CH_ALFA, "6.0.0", false), 404,
                   "unknown_version");
    expect_refused(plan("a", "0.1.6-alfa.1", "0.1.5", ADU_CH_BETA, "6.0.0", false), 404,
                   "not_visible");
    expect_refused(plan("a", "0.1.6-beta.1", "0.1.5", ADU_CH_STABLE, "6.0.0", false), 404,
                   "not_visible");
    expect_refused(plan("a", "0.1.4", "0.1.3", ADU_CH_STABLE, "6.0.0", false), 404, "yanked");
    /* even a withdrawn one cannot be a rollback target */
    expect_refused(plan("a", "0.1.4", "0.1.5", ADU_CH_STABLE, "6.0.0", true), 404, "yanked");

    /* an older release: only with allow_downgrade */
    expect_refused(plan("a", "0.1.3", "0.1.5", ADU_CH_STABLE, "6.0.0", false), 409,
                   "downgrade");
    p = plan("a", "0.1.3", "0.1.5", ADU_CH_STABLE, "6.0.0", true);
    TEST_ASSERT_TRUE(p->ok);
    TEST_ASSERT_FALSE(p->already);
    TEST_ASSERT_EQUAL_STRING("0.1.3", p->rel->version);

    /* a pre-release is older than its release */
    expect_refused(plan("a", "0.1.6-beta.1", "0.1.6", ADU_CH_ALFA, "6.0.0", false), 409,
                   "downgrade");

    /* an installed version that does not read as a version cannot be "older" */
    TEST_ASSERT_TRUE(plan("a", "0.1.3", "my-own-build", ADU_CH_STABLE, "6.0.0", false)->ok);
}

void test_install_resolve_already_and_unknown(void)
{
    load(R("0.1.5", "stable", "6.0.0") "," RY("0.1.4", "stable", "6.0.0"));

    /* the installed version named: 200 already, with no release to fetch (and
       whatever the list says about it) */
    const adu_plan_t *p = plan("a", "0.1.5", "0.1.5", ADU_CH_STABLE, "6.0.0", false);

    TEST_ASSERT_TRUE(p->ok);
    TEST_ASSERT_TRUE(p->already);
    TEST_ASSERT_EQUAL(200, p->http);
    TEST_ASSERT_NULL(p->rel);
    TEST_ASSERT_TRUE(plan("a", "0.1.4", "0.1.4", ADU_CH_STABLE, "6.0.0", false)->already);
    TEST_ASSERT_TRUE(plan("a", "1.2.3", "1.2.3", ADU_CH_STABLE, "6.0.0", false)->already);

    /* an add-on that is not installed: no catalog, so unknown_addon, with or
       without a version (a catalog id of the list included) */
    expect_refused(plan("a", "0.1.5", NULL, ADU_CH_STABLE, "6.0.0", false), 404,
                   "unknown_addon");
    expect_refused(plan("b", NULL, NULL, ADU_CH_STABLE, "6.0.0", false), 404,
                   "unknown_addon");
    expect_refused(plan(NULL, NULL, "0.1.0", ADU_CH_STABLE, "6.0.0", false), 404,
                   "unknown_addon");

    /* installed but not in the list */
    expect_refused(plan("zzz", NULL, "0.1.0", ADU_CH_STABLE, "6.0.0", false), 404,
                   "unknown_addon");
    expect_refused(plan("zzz", "0.1.5", "0.1.0", ADU_CH_STABLE, "6.0.0", false), 404,
                   "unknown_addon");

    /* no list at all */
    adu_install_resolve(NULL, "a", NULL, "0.1.0", ADU_CH_STABLE, "6.0.0",
                        addon_manager_firmware_ok, false, &s_plan);
    expect_refused(&s_plan, 404, "unknown_addon");
}

static addon_perms_t perms_of(const char *csv)
{
    const char *names[12];
    char tmp[200];
    addon_perms_t p;
    char why[80];
    size_t n = 0;

    snprintf(tmp, sizeof(tmp), "%s", csv);

    for (char *t = strtok(tmp, ","); t != NULL && n < 12; t = strtok(NULL, ","))
    {
        names[n++] = t;         /* strtok cut them out of tmp, which lives on */
    }

    TEST_ASSERT_EQUAL(ESP_OK, addon_manager_perms_parse(names, n, &p, why, sizeof(why)));
    return p;
}

void test_install_confirm(void)
{
    char added[ADU_ADDED_LEN];
    addon_perms_t old = perms_of("serial,store");
    addon_perms_t same = perms_of("store,serial");
    addon_perms_t more = perms_of("serial,store,values.read");
    addon_perms_t more2 = perms_of("serial,store,values.read,publish");

    /* nothing added: no confirm is needed, `added` is empty */
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &same, NULL, added, sizeof(added)));
    TEST_ASSERT_EQUAL_STRING("", added);
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &same, "values.read", added, sizeof(added)));

    /* fewer permissions than installed: nothing added either */
    addon_perms_t less = perms_of("store");

    TEST_ASSERT_TRUE(adu_confirm_check(&old, &less, NULL, added, sizeof(added)));
    TEST_ASSERT_EQUAL_STRING("", added);

    /* added: needs the confirm, and `added` names it */
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more, NULL, added, sizeof(added)));
    TEST_ASSERT_EQUAL_STRING("values.read", added);
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more, "", added, sizeof(added)));
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &more, "values.read", added, sizeof(added)));

    /* a stale confirm (the release now asks for more) and a confirm for what
       is not added both fail */
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more2, "values.read", added, sizeof(added)));
    TEST_ASSERT_TRUE(adu_names_same_set(added, "values.read,publish"));
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more, "values.read,publish", added,
                                        sizeof(added)));
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more, "publish", added, sizeof(added)));
    TEST_ASSERT_FALSE(adu_confirm_check(&old, &more, "values", added, sizeof(added)));

    /* the set, in any order, a name twice counting once */
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &more2, "values.read,publish", added,
                                       sizeof(added)));
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &more2, "publish,values.read", added,
                                       sizeof(added)));
    TEST_ASSERT_TRUE(adu_confirm_check(&old, &more2, "publish,values.read,publish", added,
                                       sizeof(added)));

    /* implications: ble.scan includes ble.state, plain `serial` covers serial:V:P */
    addon_perms_t state = perms_of("ble.state");
    addon_perms_t scan = perms_of("ble.scan");

    TEST_ASSERT_TRUE(adu_confirm_check(&scan, &state, NULL, added, sizeof(added)));
    TEST_ASSERT_FALSE(adu_confirm_check(&state, &scan, NULL, added, sizeof(added)));
    TEST_ASSERT_EQUAL_STRING("ble.scan", added);
    addon_perms_t any = perms_of("serial");
    addon_perms_t one = perms_of("serial:1234:5678");

    TEST_ASSERT_TRUE(adu_confirm_check(&any, &one, NULL, added, sizeof(added)));
    TEST_ASSERT_FALSE(adu_confirm_check(&one, &any, NULL, added, sizeof(added)));
    TEST_ASSERT_EQUAL_STRING("serial", added);
}

void test_install_memory_bounds(void)
{
    /* PSRAM: the largest free block at least size + 256 KB, to the byte */
    TEST_ASSERT_TRUE(adu_psram_ok(71680U + 262144U, 71680U));
    TEST_ASSERT_FALSE(adu_psram_ok(71680U + 262144U - 1U, 71680U));
    TEST_ASSERT_TRUE(adu_psram_ok(204800U + 262144U, 204800U));
    TEST_ASSERT_FALSE(adu_psram_ok(204800U + 262143U, 204800U));
    TEST_ASSERT_FALSE(adu_psram_ok(0, 1U));
    TEST_ASSERT_TRUE(adu_psram_ok(262145U, 1U));

    /* the TLS pre-flight: internal free >= 24 KB and the largest block >= 8 KB */
    TEST_ASSERT_TRUE(adu_tls_ram_ok(24576U, 8192U));
    TEST_ASSERT_FALSE(adu_tls_ram_ok(24575U, 8192U));
    TEST_ASSERT_FALSE(adu_tls_ram_ok(24576U, 8191U));
    TEST_ASSERT_FALSE(adu_tls_ram_ok(0, 0));
    TEST_ASSERT_TRUE(adu_tls_ram_ok(100000U, 50000U));

    /* Content-Length must equal the listed size: one more, one less, unknown */
    TEST_ASSERT_TRUE(adu_length_ok(71680, 71680U));
    TEST_ASSERT_FALSE(adu_length_ok(71681, 71680U));
    TEST_ASSERT_FALSE(adu_length_ok(71679, 71680U));
    TEST_ASSERT_FALSE(adu_length_ok(-1, 71680U));
    TEST_ASSERT_FALSE(adu_length_ok(0, 71680U));
    TEST_ASSERT_TRUE(adu_length_ok(204800, 204800U));
}

void test_install_verify(void)
{
    /* the digest of "abc" */
    static const uint8_t ABC[32] =
    {
        0xba, 0x78, 0x16, 0xbf, 0x8f, 0x01, 0xcf, 0xea, 0x41, 0x41, 0x40, 0xde,
        0x5d, 0xae, 0x22, 0x23, 0xb0, 0x03, 0x61, 0xa3, 0x96, 0x17, 0x7a, 0x9c,
        0xb4, 0x10, 0xff, 0x61, 0xf2, 0x00, 0x15, 0xad,
    };
    static const char ABC_HEX[] =
        "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad";
    char hex[65];

    adu_digest_hex(ABC, hex);
    TEST_ASSERT_EQUAL_STRING(ABC_HEX, hex);

    TEST_ASSERT_EQUAL_STRING("", adu_verify(3, 3, ABC, ABC_HEX));
    TEST_ASSERT_EQUAL_STRING("size_mismatch", adu_verify(2, 3, ABC, ABC_HEX));
    TEST_ASSERT_EQUAL_STRING("size_mismatch", adu_verify(4, 3, ABC, ABC_HEX));
    TEST_ASSERT_EQUAL_STRING("size_mismatch", adu_verify(0, 3, ABC, ABC_HEX));
    TEST_ASSERT_EQUAL_STRING("sha256_mismatch", adu_verify(
        3, 3, ABC, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ae"));
    TEST_ASSERT_EQUAL_STRING("sha256_mismatch", adu_verify(
        3, 3, ABC, "BA7816BF8F01CFEA414140DE5DAE2223B00361A396177A9CB410FF61F20015AD"));
    TEST_ASSERT_EQUAL_STRING("sha256_mismatch", adu_verify(3, 3, ABC, ""));
    TEST_ASSERT_EQUAL_STRING("sha256_mismatch", adu_verify(3, 3, ABC, NULL));
    /* the size is judged first */
    TEST_ASSERT_EQUAL_STRING("size_mismatch", adu_verify(2, 3, ABC, "x"));
}

void test_install_failure_words(void)
{
    /* what is asked again: a transport failure and a 5xx; nothing else */
    TEST_ASSERT_TRUE(adu_fetch_retryable("fetch_failed"));
    TEST_ASSERT_TRUE(adu_fetch_retryable("http_500"));
    TEST_ASSERT_TRUE(adu_fetch_retryable("http_503"));
    TEST_ASSERT_TRUE(adu_fetch_retryable("http_599"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("http_404"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("http_403"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("http_600"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("http_5"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("http_5000"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("cert_expired"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("size_mismatch"));
    TEST_ASSERT_FALSE(adu_fetch_retryable("aborted"));
    TEST_ASSERT_FALSE(adu_fetch_retryable(""));
    TEST_ASSERT_FALSE(adu_fetch_retryable(NULL));

    /* how addon_manager's refusal is named: the two sentences of the want_*
       check are package_mismatch (the second is the real constant), the rest
       is install_refused */
    TEST_ASSERT_EQUAL_STRING("package_mismatch", adu_install_refusal_code(
        "the package is meshtastic 0.1.6, the release list says meshtastic 0.1.5"));
    TEST_ASSERT_EQUAL_STRING("package_mismatch", adu_install_refusal_code(
        "the package is other 0.1.5, the release list says meshtastic 0.1.5"));
    TEST_ASSERT_EQUAL_STRING("package_mismatch",
                             adu_install_refusal_code(ADDON_WCA_ERR_PERMS));
    TEST_ASSERT_EQUAL_STRING("install_refused", adu_install_refusal_code(ADDON_WCA_ERR_BUSY));
    TEST_ASSERT_EQUAL_STRING("install_refused", adu_install_refusal_code(
        "the package is larger than 200 KB"));
    TEST_ASSERT_EQUAL_STRING("install_refused", adu_install_refusal_code(
        "the package is not a .wca archive"));
    TEST_ASSERT_EQUAL_STRING("install_refused", adu_install_refusal_code(""));
    TEST_ASSERT_EQUAL_STRING("install_refused", adu_install_refusal_code(NULL));
}

void test_install_sentences(void)
{
    static const struct
    {
        const char *code;
        int status;
        const char *text;
    } ALL[] =
    {
        { "busy", 409, "another add-on update job is running" },
        { "busy_firmware", 409, "a firmware update or upload is running: add-on updates wait" },
        { "no_network", 409, "the device is not connected to a network" },
        { "no_source", 409, "there is no address to read the add-on list from yet" },
        { "not_https", 409,
          "the add-on list address is plain http: updates go over https only" },
        { "no_list", 409, "the release repository has no add-on list" },
        { "no_manifest", 409,
          "the add-on release list has not been read yet: check for updates first" },
        { "unknown_addon", 404,
          "that add-on is not installed here, or the release list does not have it" },
        { "unknown_version", 404, "the release list has no such version of this add-on" },
        { "not_visible", 404, "that release is not on this device's update channel" },
        { "yanked", 404, "that release was withdrawn and cannot be installed" },
        { "up_to_date", 409, "this add-on is already up to date" },
        { "needs_firmware", 409, "that release needs a newer firmware than this device runs" },
        { "needs_confirm_permissions", 409,
          "that release asks for more permissions: confirm them to install it" },
        { "downgrade", 409, "that is an older version: it installs only with allow_downgrade" },
        { "cellular_blocked", 409,
          "add-on downloads wait for WiFi: the device is on mobile data" },
        { "insufficient_ram", 409, "not enough free memory for a secure download right now" },
        { "no_memory", 409, "not enough free external memory to hold the package right now" },
        { "changed", 409, "the add-on was changed by something else while the update was "
                          "fetched: nothing was overwritten" },
        { "no_job", 409, "no add-on install is running" },
        { "too_late", 409, "the package is being installed and can no longer be stopped" },
        { "bad_request", 400, "bad request" },
    };

    for (size_t i = 0; i < sizeof(ALL) / sizeof(ALL[0]); i++)
    {
        TEST_ASSERT_EQUAL_STRING(ALL[i].text, adu_code_text(ALL[i].code));
        TEST_ASSERT_EQUAL_MESSAGE(ALL[i].status, adu_code_status(ALL[i].code), ALL[i].code);
    }

    /* a code with no sentence is its own text; no code is none */
    TEST_ASSERT_EQUAL_STRING("sha256_mismatch", adu_code_text("sha256_mismatch"));
    TEST_ASSERT_EQUAL_STRING("", adu_code_text(NULL));
    TEST_ASSERT_EQUAL(409, adu_code_status(NULL));
    TEST_ASSERT_EQUAL(409, adu_code_status("anything_else"));

    /* the 400 sentences name the field and its range */
    TEST_ASSERT_EQUAL_STRING("`id` must be 1 to 15 characters of a-z, 0-9 and _",
                             adu_arg_text(ADU_ARG_ID));
    TEST_ASSERT_EQUAL_STRING("`version` must be like 0.1.5, 0.1.5-beta.2 or 0.1.5-alfa.3",
                             adu_arg_text(ADU_ARG_VERSION));
    TEST_ASSERT_EQUAL_STRING("`confirm_permissions` must be a list of at most 12 permission "
                             "names of 1 to 31 characters", adu_arg_text(ADU_ARG_CONFIRM));
    TEST_ASSERT_EQUAL_STRING("`restart` must be true or false", adu_arg_text(ADU_ARG_RESTART));
    TEST_ASSERT_EQUAL_STRING("`allow_downgrade` must be true or false",
                             adu_arg_text(ADU_ARG_DOWNGRADE));
    TEST_ASSERT_EQUAL_STRING("the body must be a JSON object", adu_arg_text(ADU_ARG_BODY));
    TEST_ASSERT_EQUAL(12, ADU_CONFIRM_MAX_NAMES);
}

void test_install_arg_rules(void)
{
    TEST_ASSERT_TRUE(adu_id_valid("meshtastic"));
    TEST_ASSERT_TRUE(adu_id_valid("a"));
    TEST_ASSERT_TRUE(adu_id_valid("abc_123_xyz_456"));          /* 15 */
    TEST_ASSERT_FALSE(adu_id_valid("abc_123_xyz_4567"));        /* 16 */
    TEST_ASSERT_FALSE(adu_id_valid(""));
    TEST_ASSERT_FALSE(adu_id_valid("Mesh"));
    TEST_ASSERT_FALSE(adu_id_valid("mesh-tastic"));
    TEST_ASSERT_FALSE(adu_id_valid("../x"));

    TEST_ASSERT_TRUE(adu_confirm_name_ok("values.read"));
    TEST_ASSERT_TRUE(adu_confirm_name_ok("serial:1234:5678"));
    TEST_ASSERT_TRUE(adu_confirm_name_ok("0123456789012345678901234567890"));     /* 31 */
    TEST_ASSERT_FALSE(adu_confirm_name_ok("01234567890123456789012345678901"));   /* 32 */
    TEST_ASSERT_FALSE(adu_confirm_name_ok(""));
    TEST_ASSERT_FALSE(adu_confirm_name_ok(NULL));
    TEST_ASSERT_FALSE(adu_confirm_name_ok("a,b"));
    TEST_ASSERT_FALSE(adu_confirm_name_ok("a b"));
    TEST_ASSERT_FALSE(adu_confirm_name_ok("a\nb"));
}
