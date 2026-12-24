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
 * @file ha_webhooks_snapshot.c
 * @brief PURE (2026-12-24): whether a push body may say `"snapshot": true`.
 *        It may when the mode is `full` (or a resync) AND no section the
 *        mode carries FAILED to build. A section that is absent because
 *        there is nothing to send (a device without an auto_pid config, an
 *        engine that is not running, no GPS fix) is not a failure: a
 *        receiver reads its absence as "no value", which is true. Host-tested.
 */
#include "ha_webhooks_private.h"

hw_section_t hw_section_outcome(esp_err_t err, bool have_data)
{
    if (err == ESP_OK)
    {
        return have_data ? HW_SECTION_BUILT : HW_SECTION_ABSENT;
    }

    /* nothing to send, not a failure (autopid_config_file.c: "no config
       file: empty tables" answers ESP_ERR_INVALID_STATE) */
    if (err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NOT_FOUND)
    {
        return HW_SECTION_ABSENT;
    }

    return HW_SECTION_FAILED;           /* ESP_ERR_NO_MEM and the rest */
}

bool hw_snapshot_whole(bool full, const hw_section_t *sections, size_t n)
{
    for (size_t i = 0; full && i < n; i++)
    {
        if (sections[i] == HW_SECTION_FAILED)
        {
            return false;
        }
    }

    return full;
}
