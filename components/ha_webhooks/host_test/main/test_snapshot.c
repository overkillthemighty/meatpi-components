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
 * @file test_snapshot.c
 * @brief The `snapshot` decision of a push body (2026-12-24, pure): a
 *        section that FAILED to build makes it false; one that is absent
 *        because there is nothing to send does not.
 */
#include "unity.h"

#include "ha_webhooks_private.h"

void test_snapshot_outcome_of_a_getter(void)
{
    TEST_ASSERT_EQUAL(HW_SECTION_BUILT, hw_section_outcome(ESP_OK, true));
    TEST_ASSERT_EQUAL(HW_SECTION_ABSENT, hw_section_outcome(ESP_OK, false));
    /* no auto_pid config file: INVALID_STATE, "empty tables" */
    TEST_ASSERT_EQUAL(HW_SECTION_ABSENT,
                      hw_section_outcome(ESP_ERR_INVALID_STATE, false));
    TEST_ASSERT_EQUAL(HW_SECTION_ABSENT,
                      hw_section_outcome(ESP_ERR_NOT_FOUND, false));
    TEST_ASSERT_EQUAL(HW_SECTION_FAILED,
                      hw_section_outcome(ESP_ERR_NO_MEM, false));
    TEST_ASSERT_EQUAL(HW_SECTION_FAILED, hw_section_outcome(ESP_FAIL, false));
}

void test_snapshot_whole_decision(void)
{
    const hw_section_t built[3] = { HW_SECTION_BUILT, HW_SECTION_BUILT,
                                    HW_SECTION_BUILT };
    const hw_section_t no_cfg[3] = { HW_SECTION_BUILT, HW_SECTION_BUILT,
                                     HW_SECTION_ABSENT };
    const hw_section_t no_data[3] = { HW_SECTION_BUILT, HW_SECTION_ABSENT,
                                      HW_SECTION_ABSENT };
    const hw_section_t lost_data[3] = { HW_SECTION_BUILT, HW_SECTION_FAILED,
                                        HW_SECTION_BUILT };
    const hw_section_t lost_cfg[3] = { HW_SECTION_BUILT, HW_SECTION_BUILT,
                                       HW_SECTION_FAILED };
    const hw_section_t lost_status[3] = { HW_SECTION_FAILED, HW_SECTION_BUILT,
                                          HW_SECTION_BUILT };

    TEST_ASSERT_TRUE(hw_snapshot_whole(true, built, 3));
    /* a device without a car profile: nothing to send is not a failure */
    TEST_ASSERT_TRUE(hw_snapshot_whole(true, no_cfg, 3));
    TEST_ASSERT_TRUE(hw_snapshot_whole(true, no_data, 3));
    TEST_ASSERT_FALSE(hw_snapshot_whole(true, lost_data, 3));
    TEST_ASSERT_FALSE(hw_snapshot_whole(true, lost_cfg, 3));
    TEST_ASSERT_FALSE(hw_snapshot_whole(true, lost_status, 3));

    /* a `changed` diff is never a snapshot, whatever was built */
    TEST_ASSERT_FALSE(hw_snapshot_whole(false, built, 3));
    TEST_ASSERT_FALSE(hw_snapshot_whole(false, lost_cfg, 3));
    TEST_ASSERT_TRUE(hw_snapshot_whole(true, built, 0));
}
