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
 * @file test_select.c
 * @brief The selection (spec section 3's table): what an installed add-on is
 *        offered. The newest visible release that is not yanked, whose min_fw
 *        the running firmware meets (addon_manager's own rule, linked in);
 *        never a downgrade; the installed version's own flags; the reasons.
 */
#include <string.h>

#include "test_fixture.h"

static adu_selection_t s_sel;

/** Select for add-on @p id of g_list. */
static const adu_selection_t *pick(const char *id, const char *installed,
                                   uint8_t channel, const char *running)
{
    adu_select(&g_list, id, installed, channel, running, addon_manager_firmware_ok, &s_sel);
    return &s_sel;
}

/** The version offered for @p installed, "" when nothing is. */
static const char *offered(const char *installed, uint8_t channel, const char *running)
{
    const adu_selection_t *s = pick("a", installed, channel, running);

    return (s->offer != NULL) ? s->offer->version : "";
}

static void load(const char *releases)
{
    static char doc[16384];

    snprintf(doc, sizeof(doc),
             "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\","
             "\"addons\":[{\"id\":\"a\",\"releases\":[%s]}]}", releases);
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(doc));
}

#define R(ver, ch, minfw) REL(ver, ch, minfw, "false", NO_PERMS, "")
#define RY(ver, ch, minfw) REL(ver, ch, minfw, "true", NO_PERMS, ",\"yank_reason\":\"bad\"")

void test_select_table(void)
{
    load(R("0.1.5", "stable", "6.0.0") "," R("0.1.4", "stable", "6.0.0") ","
         R("0.1.3", "stable", "6.0.0"));

    /* a newer visible release: available, reason "" */
    const adu_selection_t *s = pick("a", "0.1.4", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_TRUE(s->listed);
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_NOT_NULL(s->offer);
    TEST_ASSERT_EQUAL_STRING("0.1.5", s->offer->version);
    TEST_ASSERT_EQUAL_STRING("", s->reason);
    TEST_ASSERT_EQUAL_STRING("", s->needs_fw);
    TEST_ASSERT_NULL(s->blocked);
    TEST_ASSERT_TRUE(s->known);

    /* nothing newer: up_to_date */
    s = pick("a", "0.1.5", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->listed);
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);
    s = pick("a", "0.1.6", ADU_CH_STABLE, "6.0.0");         /* newer than the list */
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);
    TEST_ASSERT_FALSE(s->known);

    /* the installed version does not parse: the newest is offered */
    s = pick("a", "dev", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.1.5", s->offer->version);
    TEST_ASSERT_EQUAL_STRING("unknown_version", s->reason);
    TEST_ASSERT_FALSE(s->known);
    s = pick("a", "0.1", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("unknown_version", s->reason);
    s = pick("a", "", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("unknown_version", s->reason);
    s = pick("a", NULL, ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("unknown_version", s->reason);

    /* not in the list */
    s = pick("zzz", "1.0.0", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->listed);
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_EQUAL_STRING("not_listed", s->reason);
    s = pick(NULL, "1.0.0", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_EQUAL_STRING("not_listed", s->reason);

    /* only releases the firmware is too old for are newer: needs_firmware */
    load(R("0.2.0", "stable", "7.0.0") "," R("0.1.0", "stable", "6.0.0"));
    s = pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_NOT_NULL(s->blocked);
    TEST_ASSERT_EQUAL_STRING("0.2.0", s->blocked->version);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", s->reason);
    TEST_ASSERT_EQUAL_STRING("7.0.0", s->needs_fw);
    s = pick("a", "0.1.0", ADU_CH_STABLE, "7.0.0");          /* the firmware caught up */
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.2.0", s->offer->version);

    /* a list with a listed add-on and nothing else is still not "not_listed" */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, parse_list(
        "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"wican_pro\","
        "\"addons\":[{\"id\":\"a\"}]}"));
    s = pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->listed);
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);
}

void test_select_newest_visible(void)
{
    load(R("0.3.0", "alfa", "6.0.0") "," R("0.2.0", "beta", "6.0.0") ","
         R("0.1.1", "stable", "6.0.0") "," R("0.1.0", "stable", "6.0.0"));

    TEST_ASSERT_EQUAL_STRING("0.1.1", offered("0.1.0", ADU_CH_STABLE, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.1.0", ADU_CH_BETA, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.3.0", offered("0.1.0", ADU_CH_ALFA, "6.0.0"));

    /* a pre-release of the installed number is older than its release */
    load(R("0.2.0", "stable", "6.0.0") "," R("0.2.0-beta.2", "beta", "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.2.0-beta.2", ADU_CH_STABLE, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.2.0-beta.1", ADU_CH_BETA, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.2.0-alfa.9", ADU_CH_BETA, "6.0.0"));
    TEST_ASSERT_FALSE(pick("a", "0.2.0", ADU_CH_ALFA, "6.0.0")->available);
}

void test_select_yanked_skipped(void)
{
    /* a withdrawn release is never offered: the next one down is */
    load(RY("0.1.3", "stable", "6.0.0") "," R("0.1.2", "stable", "6.0.0") ","
         R("0.1.1", "stable", "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.1.2", offered("0.1.1", ADU_CH_STABLE, "6.0.0"));

    /* everything newer withdrawn: up to date */
    load(RY("0.1.3", "stable", "6.0.0") "," RY("0.1.2", "stable", "6.0.0") ","
         R("0.1.1", "stable", "6.0.0"));

    const adu_selection_t *s = pick("a", "0.1.1", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_NULL(s->blocked);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);

    /* a withdrawn release does not even count as one the firmware is too old for */
    load(RY("0.2.0", "stable", "9.0.0") "," R("0.1.1", "stable", "6.0.0"));
    s = pick("a", "0.1.1", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);
    TEST_ASSERT_NULL(s->blocked);
}

void test_select_channels(void)
{
    load(R("0.3.0", "alfa", "6.0.0") "," R("0.2.0", "beta", "6.0.0"));

    /* a stable device sees neither: nothing is offered */
    TEST_ASSERT_FALSE(pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0")->available);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s_sel.reason);
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.1.0", ADU_CH_BETA, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.3.0", offered("0.1.0", ADU_CH_ALFA, "6.0.0"));

    /* a release the channel does not show cannot make the firmware "too old" either */
    load(R("0.3.0", "alfa", "9.0.0") "," R("0.2.0", "stable", "6.0.0"));
    TEST_ASSERT_TRUE(pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0")->available);
    TEST_ASSERT_NULL(s_sel.blocked);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", pick("a", "0.2.0", ADU_CH_ALFA, "6.0.0")->reason);
}

void test_select_min_fw(void)
{
    /* a bare X.Y.Z accepts any build of it, a beta too; a named pre-release is strict */
    load(R("0.3.0", "stable", "6.0.0-beta.1930") "," R("0.2.0", "stable", "6.0.0"));

    const adu_selection_t *s = pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0-beta.1928");

    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.2.0", s->offer->version);
    TEST_ASSERT_EQUAL_STRING("0.3.0", s->blocked->version);
    TEST_ASSERT_EQUAL_STRING("", s->reason);
    TEST_ASSERT_EQUAL_STRING("0.2.0", offered("0.1.0", ADU_CH_STABLE, "6.0.0-beta.1929"));
    TEST_ASSERT_EQUAL_STRING("0.3.0", offered("0.1.0", ADU_CH_STABLE, "6.0.0-beta.1930"));
    TEST_ASSERT_EQUAL_STRING("0.3.0", offered("0.1.0", ADU_CH_STABLE, "6.0.0"));
    TEST_ASSERT_EQUAL_STRING("0.3.0", pick("a", "0.1.0", ADU_CH_STABLE,
                                           "6.0.0-beta.1930-3-gabc1234-dirty")->offer->version);

    /* too old for both: needs_firmware names the newest one's need */
    s = pick("a", "0.1.0", ADU_CH_STABLE, "5.9.9");
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", s->reason);
    TEST_ASSERT_EQUAL_STRING("6.0.0-beta.1930", s->needs_fw);
    TEST_ASSERT_EQUAL_STRING("0.3.0", s->blocked->version);

    /* a running version nobody can read is 0.0.0 */
    TEST_ASSERT_EQUAL_STRING("needs_firmware", pick("a", "0.1.0", ADU_CH_STABLE, "dev")->reason);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", pick("a", "0.1.0", ADU_CH_STABLE, NULL)->reason);

    /* a release that names no firmware needs none */
    load(R("0.2.0", "stable", ""));
    TEST_ASSERT_TRUE(pick("a", "0.1.0", ADU_CH_STABLE, "dev")->available);

    /* no rule at all (no function): everything fits */
    load(R("0.2.0", "stable", "99.0.0"));
    adu_select(&g_list, "a", "0.1.0", ADU_CH_STABLE, "6.0.0", NULL, &s_sel);
    TEST_ASSERT_TRUE(s_sel.available);
}

void test_select_installed_flags(void)
{
    load(R("0.1.5", "stable", "6.0.0") "," RY("0.1.4", "stable", "6.0.0") ","
         R("0.1.3", "alfa", "6.0.0"));

    /* the installed release is withdrawn: said, and the update is still offered */
    const adu_selection_t *s = pick("a", "0.1.4", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_TRUE(s->known);
    TEST_ASSERT_TRUE(s->installed_yanked);
    TEST_ASSERT_EQUAL_STRING("bad", s->yank_reason);
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.1.5", s->offer->version);

    /* installed from a channel this device does not show: still known */
    s = pick("a", "0.1.3", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->known);
    TEST_ASSERT_FALSE(s->installed_yanked);
    TEST_ASSERT_EQUAL_STRING("", s->yank_reason);

    /* an installed version the list does not know */
    s = pick("a", "0.1.2", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->known);
    TEST_ASSERT_FALSE(s->installed_yanked);
    TEST_ASSERT_TRUE(s->available);

    /* not withdrawn: known, nothing said */
    s = pick("a", "0.1.5", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_TRUE(s->known);
    TEST_ASSERT_FALSE(s->installed_yanked);
}

void test_select_no_downgrade(void)
{
    /* installed from alfa, the device now on stable: stable's older release is no update */
    load(R("0.2.0", "alfa", "6.0.0") "," R("0.1.0", "stable", "6.0.0"));

    const adu_selection_t *s = pick("a", "0.2.0", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_EQUAL_STRING("up_to_date", s->reason);
    TEST_ASSERT_TRUE(s->known);

    s = pick("a", "0.2.0-alfa.1", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->available);
    s = pick("a", "0.1.5", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->available);
    s = pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0");         /* the same is not newer */
    TEST_ASSERT_FALSE(s->available);
    s = pick("a", "0.1.0", ADU_CH_ALFA, "6.0.0");
    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.2.0", s->offer->version);
}

void test_select_unknown_version(void)
{
    /* an unreadable installed version, every candidate too new for the firmware */
    load(R("0.2.0", "stable", "7.0.0"));

    const adu_selection_t *s = pick("a", "dev", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", s->reason);
    TEST_ASSERT_EQUAL_STRING("7.0.0", s->needs_fw);

    /* no candidate at all (all withdrawn or on another channel) */
    load(RY("0.2.0", "stable", "6.0.0") "," R("0.3.0", "alfa", "6.0.0"));
    s = pick("a", "dev", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_NULL(s->offer);
    TEST_ASSERT_EQUAL_STRING("unknown_version", s->reason);

    /* an unreadable installed version that equals a listed text is not "known" by
       number but is by name: a list never carries one, so it is simply unknown */
    TEST_ASSERT_FALSE(s->known);
}

void test_select_blocked_newer(void)
{
    /* the newest newer release needs a newer firmware, an older newer one does not:
       the older one is offered and the other is remembered */
    load(R("0.4.0", "stable", "8.0.0") "," R("0.3.0", "stable", "7.0.0") ","
         R("0.2.0", "stable", "6.0.0") "," R("0.1.0", "stable", "6.0.0"));

    const adu_selection_t *s = pick("a", "0.1.0", ADU_CH_STABLE, "6.0.0");

    TEST_ASSERT_TRUE(s->available);
    TEST_ASSERT_EQUAL_STRING("0.2.0", s->offer->version);
    TEST_ASSERT_EQUAL_STRING("0.4.0", s->blocked->version);
    TEST_ASSERT_EQUAL_STRING("", s->reason);
    TEST_ASSERT_EQUAL_STRING("", s->needs_fw);

    /* the offer is never older than the installed one */
    s = pick("a", "0.2.0", ADU_CH_STABLE, "6.0.0");
    TEST_ASSERT_FALSE(s->available);
    TEST_ASSERT_EQUAL_STRING("needs_firmware", s->reason);
    TEST_ASSERT_EQUAL_STRING("8.0.0", s->needs_fw);
}
