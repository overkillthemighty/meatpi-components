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
 * @file test_main.c
 * @brief Host tests for addon_update's pure core: the version grammar and
 *        order, channel visibility, the base address and https rules, the
 *        list's address and the notes address, the source (the firmware
 *        updater's or an own one), how a check ended (a 404 is `no_list`,
 *        ok), the permission-name sets and the HA summary text. The list's
 *        parse is in test_list.c and test_list_bounds.c, the selection in
 *        test_select.c; all of them run from here.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_update_core.h"

void test_list_worked_example(void);        /* test_list.c */
void test_list_unknown_keys_ignored(void);
void test_list_refusals(void);
void test_list_wrong_device(void);
void test_list_drops_each_malformed_release(void);
void test_list_release_field_edges(void);
void test_list_permissions(void);
void test_list_ids(void);
void test_list_text_fields(void);
void test_list_sorted_newest_first(void);
void test_list_too_large(void);             /* test_list_bounds.c */
void test_list_33_addons(void);
void test_list_9_releases(void);
void test_list_pool_bound(void);
void test_list_failure_leaves_nothing(void);
void test_select_table(void);               /* test_select.c */
void test_select_newest_visible(void);
void test_select_yanked_skipped(void);
void test_select_channels(void);
void test_select_min_fw(void);
void test_select_installed_flags(void);
void test_select_no_downgrade(void);
void test_select_unknown_version(void);
void test_select_blocked_newer(void);
void test_install_resolve_offered(void);    /* test_install.c */
void test_install_resolve_needs_firmware(void);
void test_install_resolve_named(void);
void test_install_resolve_already_and_unknown(void);
void test_install_confirm(void);
void test_install_memory_bounds(void);
void test_install_verify(void);
void test_install_failure_words(void);
void test_install_sentences(void);
void test_install_arg_rules(void);
void test_job_check_request(void);          /* test_job.c */
void test_job_check_request_queued(void);
void test_job_install_start_decision(void);
void test_job_stopped_cmd(void);
void test_job_resolve_failure_code(void);
void test_job_attempt_next(void);
void test_job_length_detail(void);
void test_job_list_replace(void);
void test_job_changed_code(void);

void setUp(void)
{
}

void tearDown(void)
{
}

/* ---- the grammar and the order ------------------------------------------------- */

void test_version_grammar(void)
{
    static const char *const GOOD[] =
    {
        "0.0.0", "0.1.5", "6.0.0", "10.20.30", "65535.65535.65535",
        "0.1.5-alfa.1", "0.1.5-beta.12", "6.0.0-beta.1928", "1.0.0-alfa.0",
    };
    static const char *const BAD[] =
    {
        "", "1", "1.2", "1.2.", "1.2.3.4", "01.2.3", "1.02.3", "1.2.03", "v1.2.3",
        "1.2.3p", "1.2.3-", "1.2.3-alfa", "1.2.3-alfa.", "1.2.3-alfa.x",
        "1.2.3-alfa.01", "1.2.3-rc.1", "1.2.3-alpha.1", "1.2.3-Beta.1",
        "1.2.3-beta.1.2", "1.2.3-beta.1 ", " 1.2.3", "1.2.3+build", "65536.0.0",
        "0.65536.0", "0.0.65536", "1.2.3-beta.65536", "1.2.3-dirty",
        "1.2.3-3-gabc123", "-1.2.3", "1,2,3",
    };
    adu_version_t v;

    for (size_t i = 0; i < sizeof(GOOD) / sizeof(GOOD[0]); i++)
    {
        TEST_ASSERT_TRUE_MESSAGE(adu_version_parse(GOOD[i], &v), GOOD[i]);
    }

    for (size_t i = 0; i < sizeof(BAD) / sizeof(BAD[0]); i++)
    {
        TEST_ASSERT_FALSE_MESSAGE(adu_version_parse(BAD[i], &v), BAD[i]);
    }

    TEST_ASSERT_FALSE(adu_version_parse(NULL, &v));
    TEST_ASSERT_FALSE(adu_version_parse("1.2.3", NULL));
    TEST_ASSERT_TRUE(adu_version_parse("6.0.0-beta.1928", &v));
    TEST_ASSERT_EQUAL(6, v.major);
    TEST_ASSERT_EQUAL(0, v.minor);
    TEST_ASSERT_EQUAL(0, v.patch);
    TEST_ASSERT_EQUAL(ADU_PRE_BETA, v.pre);
    TEST_ASSERT_EQUAL(1928, v.pre_n);
    TEST_ASSERT_TRUE(adu_version_parse("0.1.5-alfa.7", &v));
    TEST_ASSERT_EQUAL(ADU_PRE_ALFA, v.pre);
    TEST_ASSERT_EQUAL(7, v.pre_n);
    TEST_ASSERT_TRUE(adu_version_parse("0.1.5", &v));
    TEST_ASSERT_EQUAL(ADU_PRE_NONE, v.pre);
}

static int cmp(const char *a, const char *b)
{
    adu_version_t x;
    adu_version_t y;

    TEST_ASSERT_TRUE_MESSAGE(adu_version_parse(a, &x), a);
    TEST_ASSERT_TRUE_MESSAGE(adu_version_parse(b, &y), b);
    return adu_version_cmp(&x, &y);
}

void test_version_order(void)
{
    /* each is below the next */
    static const char *const CHAIN[] =
    {
        "0.0.0", "0.1.4", "0.1.5-alfa.1", "0.1.5-alfa.2", "0.1.5-alfa.10",
        "0.1.5-beta.1", "0.1.5-beta.9", "0.1.5-beta.10", "0.1.5", "0.1.6-alfa.1",
        "0.1.6", "0.2.0", "0.10.0", "1.0.0-alfa.1", "1.0.0", "2.0.0",
    };

    for (size_t i = 0; i + 1 < sizeof(CHAIN) / sizeof(CHAIN[0]); i++)
    {
        TEST_ASSERT_EQUAL_MESSAGE(-1, cmp(CHAIN[i], CHAIN[i + 1]), CHAIN[i]);
        TEST_ASSERT_EQUAL_MESSAGE(1, cmp(CHAIN[i + 1], CHAIN[i]), CHAIN[i]);
        TEST_ASSERT_EQUAL_MESSAGE(0, cmp(CHAIN[i], CHAIN[i]), CHAIN[i]);
    }

    TEST_ASSERT_EQUAL(-1, cmp("9.9.9", "10.0.0"));      /* numbers, not text */
    TEST_ASSERT_EQUAL(-1, cmp("1.9.0", "1.10.0"));
}

void test_channels(void)
{
    TEST_ASSERT_EQUAL(ADU_CH_STABLE, adu_channel_from_str("stable"));
    TEST_ASSERT_EQUAL(ADU_CH_BETA, adu_channel_from_str("beta"));
    TEST_ASSERT_EQUAL(ADU_CH_ALFA, adu_channel_from_str("alfa"));
    TEST_ASSERT_EQUAL(-1, adu_channel_from_str("alpha"));
    TEST_ASSERT_EQUAL(-1, adu_channel_from_str("Stable"));
    TEST_ASSERT_EQUAL(-1, adu_channel_from_str(""));
    TEST_ASSERT_EQUAL(-1, adu_channel_from_str(NULL));
    TEST_ASSERT_EQUAL_STRING("stable", adu_channel_str(ADU_CH_STABLE));
    TEST_ASSERT_EQUAL_STRING("beta", adu_channel_str(ADU_CH_BETA));
    TEST_ASSERT_EQUAL_STRING("alfa", adu_channel_str(ADU_CH_ALFA));
    TEST_ASSERT_EQUAL_STRING("?", adu_channel_str(9));

    /* visible(stable) = {stable}; visible(beta) = {stable, beta}; visible(alfa) = all */
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_STABLE, ADU_CH_STABLE));
    TEST_ASSERT_FALSE(adu_channel_visible(ADU_CH_STABLE, ADU_CH_BETA));
    TEST_ASSERT_FALSE(adu_channel_visible(ADU_CH_STABLE, ADU_CH_ALFA));
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_BETA, ADU_CH_STABLE));
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_BETA, ADU_CH_BETA));
    TEST_ASSERT_FALSE(adu_channel_visible(ADU_CH_BETA, ADU_CH_ALFA));
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_ALFA, ADU_CH_STABLE));
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_ALFA, ADU_CH_BETA));
    TEST_ASSERT_TRUE(adu_channel_visible(ADU_CH_ALFA, ADU_CH_ALFA));
}

/* ---- addresses -------------------------------------------------------------------- */

void test_urls(void)
{
    bool http = true;

    TEST_ASSERT_TRUE(adu_url_is_https("https://raw.githubusercontent.com/x/y.json"));
    TEST_ASSERT_FALSE(adu_url_is_https("http://example.invalid:8446/m.json"));
    TEST_ASSERT_FALSE(adu_url_is_https("HTTPS://h/f"));
    TEST_ASSERT_FALSE(adu_url_is_https("https://"));
    TEST_ASSERT_FALSE(adu_url_is_https("https:///f"));
    TEST_ASSERT_FALSE(adu_url_is_https("ftp://h/f"));
    TEST_ASSERT_FALSE(adu_url_is_https(" https://h/f"));
    TEST_ASSERT_FALSE(adu_url_is_https(""));
    TEST_ASSERT_FALSE(adu_url_is_https(NULL));

    TEST_ASSERT_TRUE(adu_base_url_valid("https://h/m/", &http));
    TEST_ASSERT_FALSE(http);
    TEST_ASSERT_TRUE(adu_base_url_valid("http://h/m/", &http));
    TEST_ASSERT_TRUE(http);
    TEST_ASSERT_FALSE(adu_base_url_valid("https://x.y", NULL));      /* no slash */
    TEST_ASSERT_FALSE(adu_base_url_valid("ftp://x.y/", NULL));
    TEST_ASSERT_FALSE(adu_base_url_valid("https:///", NULL));        /* no host */
    TEST_ASSERT_FALSE(adu_base_url_valid("https://x y/", NULL));     /* a space */
    TEST_ASSERT_FALSE(adu_base_url_valid("https://x/\"/", NULL));
    TEST_ASSERT_FALSE(adu_base_url_valid("", NULL));
    TEST_ASSERT_FALSE(adu_base_url_valid(NULL, NULL));

    /* a base of 128 characters is the longest a setting can hold */
    char long_ok[ADU_BASE_URL_LEN + 4];
    char long_bad[ADU_BASE_URL_LEN + 4];

    memset(long_ok, 'a', sizeof(long_ok));
    memcpy(long_ok, "https://", 8);
    long_ok[127] = '/';
    long_ok[128] = '\0';
    TEST_ASSERT_TRUE(adu_base_url_valid(long_ok, NULL));
    memcpy(long_bad, long_ok, sizeof(long_bad));
    long_bad[128] = 'a';
    long_bad[129] = '/';
    long_bad[130] = '\0';
    TEST_ASSERT_FALSE(adu_base_url_valid(long_bad, NULL));
}

void test_list_url_and_notes(void)
{
    char out[200];

    /* <base_url><device_type>/addons/manifest.json */
    TEST_ASSERT_TRUE(adu_list_url("https://raw.githubusercontent.com/meatpiHQ/meatpi-devices/main/",
                                  "wican_pro", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("https://raw.githubusercontent.com/meatpiHQ/meatpi-devices/main/"
                             "wican_pro/addons/manifest.json", out);
    TEST_ASSERT_TRUE(adu_list_url("https://h/m/", "wican_pro", out, sizeof(out)));
    TEST_ASSERT_EQUAL_STRING("https://h/m/wican_pro/addons/manifest.json", out);
    TEST_ASSERT_FALSE(adu_list_url("https://h/m/", "wican_pro", out, 20));   /* does not fit */
    TEST_ASSERT_FALSE(adu_list_url("", "wican_pro", out, sizeof(out)));
    TEST_ASSERT_FALSE(adu_list_url(NULL, "wican_pro", out, sizeof(out)));
    TEST_ASSERT_FALSE(adu_list_url("https://h/", "", out, sizeof(out)));
    TEST_ASSERT_FALSE(adu_list_url("https://h/", NULL, out, sizeof(out)));
    TEST_ASSERT_FALSE(adu_list_url("https://h/", "x", NULL, 10));

    adu_notes_url("https://h/m/", "wican_pro/addons/notes/x/0.1.5.md", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("https://h/m/wican_pro/addons/notes/x/0.1.5.md", out);
    adu_notes_url("https://h/m/", "/n.md", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("https://h/m/n.md", out);
    adu_notes_url("https://h/m/", "https://other.example/n.md", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("https://other.example/n.md", out);
    adu_notes_url("https://h/m/", "", out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("", out);
    adu_notes_url("https://h/m/", NULL, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("", out);
    adu_notes_url("", "n.md", out, sizeof(out));        /* nothing to be relative to */
    TEST_ASSERT_EQUAL_STRING("", out);
    adu_notes_url("https://h/m/", "n.md", out, 10);     /* cut: leads nowhere, so none */
    TEST_ASSERT_EQUAL_STRING("", out);
}

/* ---- the source -------------------------------------------------------------------- */

static adu_fw_source_t fwsrc(const char *base, const char *cert, const char *ch)
{
    adu_fw_source_t f;

    memset(&f, 0, sizeof(f));
    snprintf(f.base_url, sizeof(f.base_url), "%s", base);
    snprintf(f.cert_set, sizeof(f.cert_set), "%s", cert);
    snprintf(f.channel, sizeof(f.channel), "%s", ch);
    return f;
}

void test_source_resolve(void)
{
    adu_source_t s;
    adu_fw_source_t f = fwsrc("https://fw.example/m/", "fwcerts", "beta");

    /* no provider, nothing set: no address, stable */
    adu_source_resolve("", "", -1, NULL, &s);
    TEST_ASSERT_FALSE(s.have);
    TEST_ASSERT_EQUAL(ADU_CH_STABLE, s.channel);
    TEST_ASSERT_EQUAL(ADU_FROM_DEFAULT, s.channel_from);
    adu_source_resolve(NULL, NULL, -1, NULL, &s);
    TEST_ASSERT_FALSE(s.have);

    /* the firmware updater's address, certificate set and channel */
    adu_source_resolve("", "", -1, &f, &s);
    TEST_ASSERT_TRUE(s.have);
    TEST_ASSERT_EQUAL_STRING("https://fw.example/m/", s.base_url);
    TEST_ASSERT_EQUAL_STRING("fwcerts", s.cert_set);
    TEST_ASSERT_FALSE(s.base_is_http);
    TEST_ASSERT_EQUAL(ADU_CH_BETA, s.channel);
    TEST_ASSERT_EQUAL(ADU_FROM_FIRMWARE, s.channel_from);

    /* an own address brings its own certificate set (maybe none) */
    adu_source_resolve("https://own.example/a/", "owncerts", -1, &f, &s);
    TEST_ASSERT_EQUAL_STRING("https://own.example/a/", s.base_url);
    TEST_ASSERT_EQUAL_STRING("owncerts", s.cert_set);
    adu_source_resolve("https://own.example/a/", "", -1, &f, &s);
    TEST_ASSERT_EQUAL_STRING("", s.cert_set);
    adu_source_resolve("https://own.example/a/", NULL, -1, NULL, &s);
    TEST_ASSERT_TRUE(s.have);
    TEST_ASSERT_EQUAL_STRING("", s.cert_set);

    /* an own channel beats the firmware updater's, in either direction */
    adu_source_resolve("", "", (int)ADU_CH_ALFA, &f, &s);
    TEST_ASSERT_EQUAL(ADU_CH_ALFA, s.channel);
    TEST_ASSERT_EQUAL(ADU_FROM_OWN, s.channel_from);
    adu_source_resolve("", "", (int)ADU_CH_STABLE, &f, &s);
    TEST_ASSERT_EQUAL(ADU_CH_STABLE, s.channel);
    TEST_ASSERT_EQUAL(ADU_FROM_OWN, s.channel_from);
    adu_source_resolve("", "", 7, &f, &s);              /* out of range: inherit */
    TEST_ASSERT_EQUAL(ADU_FROM_FIRMWARE, s.channel_from);

    /* a channel word the firmware updater does not give is the default */
    f = fwsrc("https://fw.example/m/", "", "nightly");
    adu_source_resolve("", "", -1, &f, &s);
    TEST_ASSERT_EQUAL(ADU_CH_STABLE, s.channel);
    TEST_ASSERT_EQUAL(ADU_FROM_DEFAULT, s.channel_from);

    /* plain http is carried, flagged, never made into https */
    adu_source_resolve("http://own.example/a/", "", -1, NULL, &s);
    TEST_ASSERT_TRUE(s.have);
    TEST_ASSERT_TRUE(s.base_is_http);

    /* an address nobody can ask over is no address */
    adu_source_resolve("own.example/a/", "x", -1, NULL, &s);
    TEST_ASSERT_FALSE(s.have);
    TEST_ASSERT_EQUAL_STRING("", s.base_url);
    f = fwsrc("not a url", "", "stable");
    adu_source_resolve("", "", -1, &f, &s);
    TEST_ASSERT_FALSE(s.have);

    /* a firmware updater that has no address leaves none */
    f = fwsrc("", "", "alfa");
    adu_source_resolve("", "", -1, &f, &s);
    TEST_ASSERT_FALSE(s.have);
    TEST_ASSERT_EQUAL(ADU_CH_ALFA, s.channel);          /* the channel still counts */
}

/* ---- how a check ended ----------------------------------------------------------------- */

void test_outcome(void)
{
    adu_outcome_t o;

    adu_outcome_from_fetch("", &o);
    TEST_ASSERT_TRUE(o.ok);
    TEST_ASSERT_EQUAL(ADU_LIST_OK, o.state);
    TEST_ASSERT_EQUAL_STRING("", o.error);
    adu_outcome_from_fetch(NULL, &o);
    TEST_ASSERT_TRUE(o.ok);

    /* 404: no add-on list at that address: calm, ok, not an error */
    adu_outcome_from_fetch("not_found", &o);
    TEST_ASSERT_TRUE(o.ok);
    TEST_ASSERT_EQUAL(ADU_LIST_NO_LIST, o.state);
    TEST_ASSERT_EQUAL_STRING("", o.error);
    TEST_ASSERT_EQUAL_STRING("no_list", adu_list_state_str(o.state));

    adu_outcome_from_fetch("not_https", &o);
    TEST_ASSERT_FALSE(o.ok);
    TEST_ASSERT_EQUAL(ADU_LIST_NOT_HTTPS, o.state);
    TEST_ASSERT_EQUAL_STRING("not_https", o.error);

    static const char *const ERRORS[] =
    {
        "fetch_failed", "http_503", "http_500", "truncated", "too_large",
        "list_invalid", "list_wrong_device", "cert_expired", "cert_future",
        "cert_name", "cert_untrusted", "cert", "no_memory", "bad_url",
    };

    for (size_t i = 0; i < sizeof(ERRORS) / sizeof(ERRORS[0]); i++)
    {
        adu_outcome_from_fetch(ERRORS[i], &o);
        TEST_ASSERT_FALSE_MESSAGE(o.ok, ERRORS[i]);
        TEST_ASSERT_EQUAL_MESSAGE(ADU_LIST_ERROR, o.state, ERRORS[i]);
        TEST_ASSERT_EQUAL_STRING(ERRORS[i], o.error);
    }

    TEST_ASSERT_EQUAL_STRING("never", adu_list_state_str(ADU_LIST_NEVER));
    TEST_ASSERT_EQUAL_STRING("ok", adu_list_state_str(ADU_LIST_OK));
    TEST_ASSERT_EQUAL_STRING("error", adu_list_state_str(ADU_LIST_ERROR));
    TEST_ASSERT_EQUAL_STRING("not_https", adu_list_state_str(ADU_LIST_NOT_HTTPS));

    TEST_ASSERT_EQUAL_STRING("", adu_parse_code(ADU_PARSE_OK));
    TEST_ASSERT_EQUAL_STRING("list_invalid", adu_parse_code(ADU_PARSE_INVALID));
    TEST_ASSERT_EQUAL_STRING("list_wrong_device", adu_parse_code(ADU_PARSE_WRONG_DEVICE));
    TEST_ASSERT_EQUAL_STRING("too_large", adu_parse_code(ADU_PARSE_TOO_LARGE));
}

/* ---- the confirm set and the HA text ------------------------------------------------------ */

void test_names_same_set(void)
{
    TEST_ASSERT_TRUE(adu_names_same_set("", ""));
    TEST_ASSERT_TRUE(adu_names_same_set("values.read", "values.read"));
    TEST_ASSERT_TRUE(adu_names_same_set("serial,values.read", "values.read,serial"));
    TEST_ASSERT_TRUE(adu_names_same_set("a,b,c", "c,a,b"));
    TEST_ASSERT_TRUE(adu_names_same_set("a,a,b", "b,a"));          /* a name twice counts once */
    TEST_ASSERT_FALSE(adu_names_same_set("values.read", ""));
    TEST_ASSERT_FALSE(adu_names_same_set("", "values.read"));
    TEST_ASSERT_FALSE(adu_names_same_set("serial", "values.read"));
    TEST_ASSERT_FALSE(adu_names_same_set("serial,store", "serial"));
    TEST_ASSERT_FALSE(adu_names_same_set("serial", "serial,store"));
    TEST_ASSERT_FALSE(adu_names_same_set("ble.scan", "ble.state"));
    TEST_ASSERT_FALSE(adu_names_same_set("serial", "serial:1234:5678"));   /* not a prefix match */
    TEST_ASSERT_FALSE(adu_names_same_set(NULL, ""));
    TEST_ASSERT_FALSE(adu_names_same_set("", NULL));
}

void test_ha_names(void)
{
    const char *ids[] = { "meshtastic", "ridgid", "switchbot", "memwatch" };
    const char *vs[] = { "0.1.5", "0.1.1", "2.0.0", "1.2.3" };
    char out[97];

    adu_ha_names(ids, vs, 0, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("", out);
    adu_ha_names(ids, vs, 1, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5", out);
    adu_ha_names(ids, vs, 2, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5, ridgid 0.1.1", out);
    adu_ha_names(ids, vs, 4, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5, ridgid 0.1.1, switchbot 2.0.0, "
                             "memwatch 1.2.3", out);

    /* cut at an add-on, ending with ", +N" for the ones left out */
    char small[40];

    adu_ha_names(ids, vs, 4, small, 30);                    /* room for one name, not two */
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5, +3", small);
    adu_ha_names(ids, vs, 4, small, 40);                    /* room for two names, not three */
    TEST_ASSERT_EQUAL_STRING("meshtastic 0.1.5, ridgid 0.1.1, +2", small);

    /* the cut keeps its own text inside the buffer for every size */
    for (size_t cap = 1; cap < 80; cap++)
    {
        char buf[100];

        memset(buf, 'x', sizeof(buf));
        adu_ha_names(ids, vs, 4, buf, cap);
        TEST_ASSERT_TRUE_MESSAGE(strlen(buf) < cap, "inside the buffer");
        TEST_ASSERT_EQUAL_CHAR('x', buf[cap]);              /* nothing written past it */
    }

    /* not even the first fits: just "+N" */
    char tiny[8];

    adu_ha_names(ids, vs, 4, tiny, sizeof(tiny));
    TEST_ASSERT_EQUAL_STRING("+4", tiny);

    /* ten names: the count has two digits */
    const char *ids10[10];
    const char *vs10[10];
    char big[97];

    for (int i = 0; i < 10; i++)
    {
        ids10[i] = "a_long_addon_id";
        vs10[i] = "10.20.30";
    }

    adu_ha_names(ids10, vs10, 10, big, sizeof(big));
    TEST_ASSERT_TRUE(strlen(big) < sizeof(big));
    TEST_ASSERT_NOT_NULL(strstr(big, ", +"));
    TEST_ASSERT_EQUAL_STRING("a_long_addon_id 10.20.30, a_long_addon_id 10.20.30, "
                             "a_long_addon_id 10.20.30, +7", big);
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_version_grammar);
    RUN_TEST(test_version_order);
    RUN_TEST(test_channels);
    RUN_TEST(test_urls);
    RUN_TEST(test_list_url_and_notes);
    RUN_TEST(test_source_resolve);
    RUN_TEST(test_outcome);
    RUN_TEST(test_names_same_set);
    RUN_TEST(test_ha_names);
    RUN_TEST(test_list_worked_example);
    RUN_TEST(test_list_unknown_keys_ignored);
    RUN_TEST(test_list_refusals);
    RUN_TEST(test_list_wrong_device);
    RUN_TEST(test_list_drops_each_malformed_release);
    RUN_TEST(test_list_release_field_edges);
    RUN_TEST(test_list_permissions);
    RUN_TEST(test_list_ids);
    RUN_TEST(test_list_text_fields);
    RUN_TEST(test_list_sorted_newest_first);
    RUN_TEST(test_list_too_large);
    RUN_TEST(test_list_33_addons);
    RUN_TEST(test_list_9_releases);
    RUN_TEST(test_list_pool_bound);
    RUN_TEST(test_list_failure_leaves_nothing);
    RUN_TEST(test_select_table);
    RUN_TEST(test_select_newest_visible);
    RUN_TEST(test_select_yanked_skipped);
    RUN_TEST(test_select_channels);
    RUN_TEST(test_select_min_fw);
    RUN_TEST(test_select_installed_flags);
    RUN_TEST(test_select_no_downgrade);
    RUN_TEST(test_select_unknown_version);
    RUN_TEST(test_select_blocked_newer);
    RUN_TEST(test_install_resolve_offered);
    RUN_TEST(test_install_resolve_needs_firmware);
    RUN_TEST(test_install_resolve_named);
    RUN_TEST(test_install_resolve_already_and_unknown);
    RUN_TEST(test_install_confirm);
    RUN_TEST(test_install_memory_bounds);
    RUN_TEST(test_install_verify);
    RUN_TEST(test_install_failure_words);
    RUN_TEST(test_install_sentences);
    RUN_TEST(test_install_arg_rules);
    RUN_TEST(test_job_check_request);
    RUN_TEST(test_job_check_request_queued);
    RUN_TEST(test_job_install_start_decision);
    RUN_TEST(test_job_stopped_cmd);
    RUN_TEST(test_job_resolve_failure_code);
    RUN_TEST(test_job_attempt_next);
    RUN_TEST(test_job_length_detail);
    RUN_TEST(test_job_list_replace);
    RUN_TEST(test_job_changed_code);
    UNITY_END();
}
