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
 * @file car_gps_private.h
 * @brief The pure half of car_gps (car_gps_core.c, host-tested): which
 *        frame a CAN id is, the three decoders, and the fix built from
 *        them. No RTOS, no IDF beyond types.
 *
 * GMLAN 29-bit ids: bits 28..26 priority, 25..13 the parameter (which
 * message), 12..0 the sender. A GPS frame is told by its parameter alone,
 * whoever sends it (OnStar is 0x97 on a 2012 Volt). Byte layouts from
 * opendbc gm_global_a_lowspeed_1818125 (Motorola order), worked out to
 * bytes; position and time verified on a 2012 Volt (2026-11-25).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "car_gps.h"

#ifdef __cplusplus
extern "C" {
#endif

#define CAR_GPS_PARAM_TIME      0x154u /* GPS_Date_and_Time_LS, 6 bytes        */
#define CAR_GPS_PARAM_POSITION  0x155u /* GPS_Geographical_Position_LS, 8 bytes */
#define CAR_GPS_PARAM_ELEV_HDG  0x156u /* GPS_Elevation_and_Heading_LS, 8 bytes */

typedef enum
{
    CAR_GPS_NONE = 0,
    CAR_GPS_TIME,
    CAR_GPS_POSITION,
    CAR_GPS_ELEV_HDG,
} car_gps_kind_t;

/** Which GPS frame @p frame_id is (29-bit only), CAR_GPS_NONE if none. */
car_gps_kind_t car_gps_kind(uint32_t frame_id, bool extended);

/** Position: lat signed 30 bits (B0 bits 5..0, B1..B3), lon signed 31 bits
 *  (B4 bits 6..0, B5..B7), both milliarcseconds; B0 bit 6 / B4 bit 7 set =
 *  invalid. @return false when short, flagged, out of range or 0/0. */
bool car_gps_decode_position(const uint8_t *d, size_t len, double *lat,
                             double *lon);

/** Date and time (UTC): year B0 + 2000, month B1 bits 3..0, day B2 bits
 *  4..0, hour B3 bits 4..0, minute B4 bits 5..0, second B5 bits 5..0;
 *  B3 bit 5 / B4 bit 6 / B5 bit 6 set = invalid. @return false when short,
 *  flagged or not a date; else the Unix seconds in @p utc_s. */
bool car_gps_decode_time(const uint8_t *d, size_t len, int64_t *utc_s);

/** The elevation and heading frame's fields, each with its own flag. */
typedef struct
{
    bool   has_heading;
    double heading_deg;   /* ((B0 & 0x0F) << 8 | B1) x 0.1; B5 bit 7 */
    bool   has_dop;
    double dop;           /* ((B2 & 0x03) << 8 | B3) x 0.1; B0 bit 4 */
    bool   has_speed;
    double speed_kmph;    /* B4; B5 bit 6                           */
    bool   has_altitude;
    double altitude_m;    /* (B5 bits 4..0, B6, B7) cm - 100000 cm; B5 bit 5 */
} car_gps_eh_t;

/** @return false when short (every field then absent). */
bool car_gps_decode_elev_heading(const uint8_t *d, size_t len,
                                 car_gps_eh_t *out);

/** Days since 1970-01-01 of a civil date (proleptic Gregorian). */
int64_t car_gps_days_from_civil(int year, unsigned month, unsigned day);

/** What the frames said so far: one per component, the poller's alone. */
typedef struct
{
    double       lat;
    double       lon;
    int64_t      pos_ms;   /* 0 = never */
    car_gps_eh_t eh;
    int64_t      eh_ms;    /* 0 = never */
    int64_t      utc_s;
    int64_t      time_ms;  /* 0 = never */
} car_gps_state_t;

/** One frame into @p st at @p now_ms (> 0), counted in @p stats.
 *  @return true when it was a new position (a new fix). */
bool car_gps_core_feed(car_gps_state_t *st, car_gps_stats_t *stats,
                       uint32_t frame_id, bool extended, const uint8_t *d,
                       size_t len, int64_t now_ms);

/** The fix @p st makes at @p now_ms: valid while the position is within
 *  CAR_GPS_LIVE_MS; the elevation/heading fields and the time when they
 *  are within that limit too. */
void car_gps_core_fix(const car_gps_state_t *st, int64_t now_ms,
                      car_gps_fix_t *out);

#ifdef __cplusplus
}
#endif
