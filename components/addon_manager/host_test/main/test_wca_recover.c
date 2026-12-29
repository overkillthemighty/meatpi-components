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

/* the third review's sentences (2026-12-29), word for word; the longest id
   still fits the buffers the install and the uninstall use */
void test_wca_unfinished_sentences(void)
{
    char buf[ADDON_ID_LEN + sizeof(ADDON_WCA_FMT_STOPPED_BUSY)];
    char id[ADDON_ID_LEN];

    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_UNFINISHED, "mesh");
    TEST_ASSERT_EQUAL_STRING("an earlier update of mesh is not finished: "
                             "restart the WiCAN, then try again", buf);
    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_OLD_KEPT, "mesh");
    TEST_ASSERT_EQUAL_STRING("the earlier copy of mesh could not be removed: "
                             "restart the WiCAN and try again", buf);
    snprintf(buf, sizeof(buf), ADDON_WCA_FMT_STOPPED_BUSY, "mesh");
    TEST_ASSERT_EQUAL_STRING("mesh was stopped, but an install is running: "
                             "try the uninstall again when it is done", buf);
    TEST_ASSERT_EQUAL_STRING("updated: restart the WiCAN to load new files",
                             ADDON_WCA_LOAD_REPLACED);

    memset(id, 'a', sizeof(id) - 1);
    id[sizeof(id) - 1] = '\0';
    TEST_ASSERT_TRUE(snprintf(buf, sizeof(buf), ADDON_WCA_FMT_STOPPED_BUSY,
                              id) < (int)sizeof(buf));
    TEST_ASSERT_TRUE(snprintf(buf, sizeof(buf), ADDON_WCA_FMT_OLD_KEPT, id) <
                     (int)sizeof(buf));
    TEST_ASSERT_TRUE(snprintf(buf, sizeof(buf), ADDON_WCA_FMT_UNFINISHED,
                              id) < (int)sizeof(buf));
}
