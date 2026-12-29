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
 * @file test_wca_recover.c
 * @brief Boot recovery's decision for an .old_<id> (2026-12-29): every
 *        combination of "<id> exists", "<id> has a manifest.json" and
 *        ".old_<id> has a manifest.json", and the sentence a slot shows
 *        when an upgrade replaced its folder.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "addon_manager_private.h"
#include "addon_wca.h"

void test_wca_recover_action_table(void)
{
    /* no good .old_<id>: it is a leftover, whatever <id> is */
    TEST_ASSERT_EQUAL(ADDON_RECOVER_DISCARD,
                      addon_recover_action(false, false, false));
    TEST_ASSERT_EQUAL(ADDON_RECOVER_DISCARD,
                      addon_recover_action(true, false, false));
    TEST_ASSERT_EQUAL(ADDON_RECOVER_DISCARD,
                      addon_recover_action(true, true, false));

    /* a good .old_<id>, <id> missing: the swap was cut, put it back */
    TEST_ASSERT_EQUAL(ADDON_RECOVER_RESTORE,
                      addon_recover_action(false, false, true));

    /* a good .old_<id>, <id> with only a kv.json or a flag: replaced */
    TEST_ASSERT_EQUAL(ADDON_RECOVER_REPLACE,
                      addon_recover_action(true, false, true));

    /* both good: the swap finished, the old one is the leftover */
    TEST_ASSERT_EQUAL(ADDON_RECOVER_DISCARD,
                      addon_recover_action(true, true, true));
}

void test_wca_recover_action_impossible(void)
{
    /* a manifest in a folder that is not there cannot be: the folder
       is taken as missing */
    TEST_ASSERT_EQUAL(ADDON_RECOVER_DISCARD,
                      addon_recover_action(false, true, false));
    TEST_ASSERT_EQUAL(ADDON_RECOVER_RESTORE,
                      addon_recover_action(false, true, true));
}

void test_wca_replaced_sentence(void)
{
    char buf[ADDON_DETAIL_LEN];
    char ver[ADDON_VERSION_LEN];

    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_REPLACED, "1.2.3");
    TEST_ASSERT_EQUAL_STRING("updated to 1.2.3: restart the WiCAN to start it",
                             buf);

    /* the longest version still fits the detail field whole */
    memset(ver, 'v', sizeof(ver) - 1);
    ver[sizeof(ver) - 1] = '\0';
    TEST_ASSERT_TRUE(snprintf(buf, sizeof(buf), ADDON_WCA_FMT_REPLACED, ver) <
                     (int)sizeof(buf));
}
