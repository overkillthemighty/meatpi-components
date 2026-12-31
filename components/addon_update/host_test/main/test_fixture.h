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
 * @file test_fixture.h
 * @brief Shared by the addon_update host tests: the worked example of the
 *        release list (spec section 3) as macros to compose variations from,
 *        and one parsed list the tests share.
 */
#pragma once

#include "unity.h"

#include "addon_update_core.h"

#define SHA "0011223344556677889900aabbccddeeff0011223344556677889900aabbccdd"

#define PKG(size) \
    "\"package\":{\"url\":\"https://github.com/o/r/releases/download/x/x.wca\"," \
    "\"size\":" size ",\"sha256\":\"" SHA "\",\"sig\":\"reserved\"}"

/* one release; `minfw` "" is a release that names none; `extra` carries more members */
#define REL(ver, ch, minfw, yanked, perms, extra) \
    "{\"version\":\"" ver "\",\"channel\":\"" ch "\",\"date\":\"2026-12-30\"," \
    "\"summary\":\"Release " ver ".\",\"notes\":\"wican_pro/addons/notes/x/" ver ".md\"," \
    "\"min_fw\":\"" minfw "\",\"permissions\":" perms "," \
    "\"resources\":{\"psram_kb\":192,\"sd_kb\":1024,\"cpu\":\"normal\"}," \
    PKG("71680") ",\"yanked\":" yanked extra "}"

#define ADDON(id, releases) \
    "{\"id\":\"" id "\",\"name\":\"Name of " id "\",\"summary\":\"About " id ".\"," \
    "\"homepage\":\"https://example.org/" id "\",\"releases\":[" releases "]}"

#define LIST(dev, addons) \
    "{\"schema\":1,\"kind\":\"addons\",\"device_type\":\"" dev "\"," \
    "\"source_repo\":\"o/r\",\"updated\":\"2026-12-30T22:00:00Z\"," \
    "\"addons\":[" addons "]}"

#define NO_PERMS "[]"

/** The list the tests parse into. */
extern adu_list_t g_list;

/** Parse @p json as wican_pro's list into g_list. */
adu_parse_rc_t parse_list(const char *json);

/** The release of @p id with @p version in g_list, NULL when none. */
const adu_release_t *find_rel(const char *id, const char *version);
