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
 * @file test_reduced.c
 * @brief Reduced pushes on chosen networks (2026-12-24, pure): the list
 *        match (blanks ignored, case sensitive like `networks`), `usb`,
 *        `gps`, an unknown key, the interval at the range edges, one resync
 *        when reduced mode is left, and a reduced push never `snapshot`.
 */
#include <string.h>

#include "unity.h"

#include "ha_webhooks_private.h"

void test_reduced_list_match(void)
{
    TEST_ASSERT_FALSE(hw_list_has("", "Home"));
    TEST_ASSERT_FALSE(hw_list_has(NULL, "Home"));
    TEST_ASSERT_FALSE(hw_list_has("Home", ""));
    TEST_ASSERT_TRUE(hw_list_has("Home", "Home"));
    TEST_ASSERT_TRUE(hw_list_has("  Phone , Home  ,usb", "Home"));
    TEST_ASSERT_TRUE(hw_list_has("  Phone , Home  ,usb", "Phone"));
    TEST_ASSERT_TRUE(hw_list_has("  Phone , Home  ,usb", "usb"));
    /* whole names, and the case matters, as it does for `networks` */
    TEST_ASSERT_FALSE(hw_list_has("Home WiFi", "Home"));
    TEST_ASSERT_FALSE(hw_list_has("Home", "Home WiFi"));
    TEST_ASSERT_FALSE(hw_list_has("home", "Home"));
    TEST_ASSERT_FALSE(hw_list_has("USB", "usb"));
    /* a name with a blank inside keeps it */
    TEST_ASSERT_TRUE(hw_list_has("Car hotspot,Home", "Car hotspot"));
}

void test_reduced_list_any(void)
{
    TEST_ASSERT_FALSE(hw_list_any(NULL));
    TEST_ASSERT_FALSE(hw_list_any(""));
    TEST_ASSERT_FALSE(hw_list_any("  , ,"));
    TEST_ASSERT_TRUE(hw_list_any("usb"));
    TEST_ASSERT_TRUE(hw_list_any(" , Phone"));
}

void test_reduced_decide(void)
{
    /* feature off: an empty list never reduces, whatever the link is */
    TEST_ASSERT_FALSE(hw_reduced_decide("", true, true));
    TEST_ASSERT_FALSE(hw_reduced_decide(NULL, true, true));
    TEST_ASSERT_FALSE(hw_reduced_decide(" , ", true, true));
    /* a listed WiFi network */
    TEST_ASSERT_TRUE(hw_reduced_decide("Phone", true, false));
    TEST_ASSERT_FALSE(hw_reduced_decide("Phone", false, false));
    /* `usb` counts only on a USB adapter uplink */
    TEST_ASSERT_TRUE(hw_reduced_decide("usb", false, true));
    TEST_ASSERT_TRUE(hw_reduced_decide("Phone, usb", false, true));
    TEST_ASSERT_FALSE(hw_reduced_decide("usb", false, false));
    /* a USB uplink does not reduce when `usb` is not listed */
    TEST_ASSERT_FALSE(hw_reduced_decide("Phone", false, true));
    /* a space-less case mismatch of `usb` is another name */
    TEST_ASSERT_FALSE(hw_reduced_decide("USB", false, true));
}

void test_reduced_keys_and_gps(void)
{
    const char *keys = "SOC, gps ,Speed";

    TEST_ASSERT_TRUE(hw_list_has(keys, "SOC"));
    TEST_ASSERT_TRUE(hw_list_has(keys, "Speed"));
    TEST_ASSERT_TRUE(hw_list_has(keys, "gps"));
    TEST_ASSERT_FALSE(hw_list_has(keys, "soc"));      /* case */
    TEST_ASSERT_FALSE(hw_list_has(keys, "Odometer")); /* unknown */
    TEST_ASSERT_FALSE(hw_list_has("SOC", "gps"));
    TEST_ASSERT_FALSE(hw_list_has("", "gps"));
}

void test_reduced_interval(void)
{
    /* not reduced: the normal interval, the reduced one is not looked at */
    TEST_ASSERT_EQUAL_UINT32(60, hw_reduced_interval(false, 60, 120));
    TEST_ASSERT_EQUAL_UINT32(60, hw_reduced_interval(false, 60, 0));
    /* reduced: the reduced one, inside 15..3600 */
    TEST_ASSERT_EQUAL_UINT32(120, hw_reduced_interval(true, 60, 120));
    TEST_ASSERT_EQUAL_UINT32(15, hw_reduced_interval(true, 60, 15));
    TEST_ASSERT_EQUAL_UINT32(3600, hw_reduced_interval(true, 60, 3600));
    /* outside the range (a hand-edited file): held at the edge */
    TEST_ASSERT_EQUAL_UINT32(15, hw_reduced_interval(true, 60, 14));
    TEST_ASSERT_EQUAL_UINT32(15, hw_reduced_interval(true, 60, 0));
    TEST_ASSERT_EQUAL_UINT32(3600, hw_reduced_interval(true, 60, 3601));
}

void test_reduced_each_move_forces_exactly_one_resync(void)
{
    bool was = false;
    int resyncs = 0;
    const bool lap[] = { false, false, true, true, true, false, false,
                         true, false, false };
    int entered = 0;

    for (size_t i = 0; i < sizeof(lap) / sizeof(lap[0]); i++)
    {
        hw_red_move_t m = hw_reduced_step(&was, lap[i]);

        if (m == HW_RED_ENTERED)
        {
            entered++;
        }

        if (hw_reduced_forces_resync(m))
        {
            resyncs++;
        }
    }

    TEST_ASSERT_EQUAL_INT(2, entered);
    TEST_ASSERT_EQUAL_INT(4, resyncs);  /* one per move, none on a quiet lap */
    TEST_ASSERT_FALSE(was);

    /* each move on its own */
    was = false;
    TEST_ASSERT_EQUAL(HW_RED_NONE, hw_reduced_step(&was, false));
    TEST_ASSERT_EQUAL(HW_RED_ENTERED, hw_reduced_step(&was, true));
    TEST_ASSERT_EQUAL(HW_RED_NONE, hw_reduced_step(&was, true));
    TEST_ASSERT_EQUAL(HW_RED_LEFT, hw_reduced_step(&was, false));
    TEST_ASSERT_EQUAL(HW_RED_NONE, hw_reduced_step(&was, false));
    TEST_ASSERT_FALSE(hw_reduced_forces_resync(HW_RED_NONE));
    /* entering: the diff caches are stale for the first full build */
    TEST_ASSERT_TRUE(hw_reduced_forces_resync(HW_RED_ENTERED));
    TEST_ASSERT_TRUE(hw_reduced_forces_resync(HW_RED_LEFT));
}

void test_reduced_push_never_carries_snapshot(void)
{
    bool snapshot = true;
    bool partial = false;
    uint32_t next_s = 99;

    /* reduced: partial, never snapshot, even for a whole build; next_s is
       the reduced interval */
    hw_push_markers(true, true, 300, &snapshot, &partial, &next_s);
    TEST_ASSERT_FALSE(snapshot);
    TEST_ASSERT_TRUE(partial);
    TEST_ASSERT_EQUAL_UINT32(300, next_s);
    hw_push_markers(true, false, 15, &snapshot, &partial, &next_s);
    TEST_ASSERT_FALSE(snapshot);
    TEST_ASSERT_TRUE(partial);
    TEST_ASSERT_EQUAL_UINT32(15, next_s);

    /* not reduced: the snapshot flag as before, no partial, no next_s */
    hw_push_markers(false, true, 300, &snapshot, &partial, &next_s);
    TEST_ASSERT_TRUE(snapshot);
    TEST_ASSERT_FALSE(partial);
    TEST_ASSERT_EQUAL_UINT32(0, next_s);
    hw_push_markers(false, false, 300, &snapshot, &partial, &next_s);
    TEST_ASSERT_FALSE(snapshot);
    TEST_ASSERT_FALSE(partial);
    TEST_ASSERT_EQUAL_UINT32(0, next_s);
}

void test_reduced_config_due_rules(void)
{
    hw_config_t a;
    hw_config_t b;

    /* due when asked, or when the text changed; not otherwise */
    TEST_ASSERT_TRUE(hw_config_due(true, 5, 5));
    TEST_ASSERT_TRUE(hw_config_due(false, 5, 6));
    TEST_ASSERT_FALSE(hw_config_due(false, 5, 5));
    TEST_ASSERT_EQUAL_UINT32(hw_hash32(NULL), hw_hash32(""));
    TEST_ASSERT_NOT_EQUAL(hw_hash32("{\"pids\":[]}"),
                          hw_hash32("{\"pids\":[1]}"));
    TEST_ASSERT_EQUAL_UINT32(hw_hash32("abc"), hw_hash32("abc"));

    /* a failed load keeps the flag (not settled); built or none is over */
    TEST_ASSERT_TRUE(hw_config_settled(HW_SECTION_BUILT));
    TEST_ASSERT_TRUE(hw_config_settled(HW_SECTION_ABSENT));
    TEST_ASSERT_FALSE(hw_config_settled(HW_SECTION_FAILED));

    /* new reduced_keys make the tables due again */
    memset(&a, 0, sizeof(a));
    b = a;
    TEST_ASSERT_FALSE(hw_config_keys_changed(&a, &b));
    strlcpy(b.reduced_keys, "SOC", sizeof(b.reduced_keys));
    TEST_ASSERT_TRUE(hw_config_keys_changed(&a, &b));
    strlcpy(a.reduced_keys, "SOC", sizeof(a.reduced_keys));
    TEST_ASSERT_FALSE(hw_config_keys_changed(&a, &b));
}

void test_reduced_usb_uplink(void)
{
    /* no USB link: never */
    TEST_ASSERT_FALSE(hw_usb_uplink(false, NULL));
    TEST_ASSERT_FALSE(hw_usb_uplink(false, "u4"));
    /* the link is up and holds the default route (alone, or over a
       connected station with prefer_usb_route) */
    TEST_ASSERT_TRUE(hw_usb_uplink(true, "u0"));
    TEST_ASSERT_TRUE(hw_usb_uplink(true, "u4"));
    /* up but the route is elsewhere, or unknown */
    TEST_ASSERT_FALSE(hw_usb_uplink(true, NULL));
    TEST_ASSERT_FALSE(hw_usb_uplink(true, ""));
    TEST_ASSERT_FALSE(hw_usb_uplink(true, "WIFI_STA_DEF"));
    TEST_ASSERT_FALSE(hw_usb_uplink(true, "u42"));
    TEST_ASSERT_FALSE(hw_usb_uplink(true, "ux"));
}
