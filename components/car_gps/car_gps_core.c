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
 * @file car_gps_core.c
 * @brief PURE: the GMLAN GPS frames decoded, and the fix built from them
 *        (car_gps_private.h). Host-tested.
 */
#include "car_gps_private.h"

#include <string.h>

#define MAS_PER_DEG 3600000.0 /* milliarcseconds in a degree */

car_gps_kind_t car_gps_kind(uint32_t frame_id, bool extended)
{
    if (!extended)
    {
        return CAR_GPS_NONE; /* GMLAN's parameter ids are 29-bit only */
    }

    switch ((frame_id >> 13) & 0x1FFFu)
    {
        case CAR_GPS_PARAM_TIME:     return CAR_GPS_TIME;
        case CAR_GPS_PARAM_POSITION: return CAR_GPS_POSITION;
        case CAR_GPS_PARAM_ELEV_HDG: return CAR_GPS_ELEV_HDG;
        default:                     return CAR_GPS_NONE;
    }
}

/* @p bits wide two's complement, in the low bits of @p raw */
static int32_t sign_extend(uint32_t raw, unsigned bits)
{
    uint32_t sign = 1u << (bits - 1);

    return (int32_t)((raw ^ sign) - sign);
}

bool car_gps_decode_position(const uint8_t *d, size_t len, double *lat,
                             double *lon)
{
    if (d == NULL || len < 8 || (d[0] & 0x40) != 0 || (d[4] & 0x80) != 0)
    {
        return false;
    }

    uint32_t la = ((uint32_t)(d[0] & 0x3F) << 24) | ((uint32_t)d[1] << 16) |
                  ((uint32_t)d[2] << 8) | d[3];
    uint32_t lo = ((uint32_t)(d[4] & 0x7F) << 24) | ((uint32_t)d[5] << 16) |
                  ((uint32_t)d[6] << 8) | d[7];
    double a = sign_extend(la, 30) / MAS_PER_DEG;
    double o = sign_extend(lo, 31) / MAS_PER_DEG;

    /* 0/0 is what a module sends with nothing to say, not a place */
    if (a < -90.0 || a > 90.0 || o < -180.0 || o > 180.0 ||
        (la == 0 && lo == 0))
    {
        return false;
    }

    *lat = a;
    *lon = o;
    return true;
}

int64_t car_gps_days_from_civil(int year, unsigned month, unsigned day)
{
    /* Howard Hinnant's days_from_civil: March-based years, so the leap
       day is the last day of the year */
    int y = year - (month <= 2 ? 1 : 0);
    int era = (y >= 0 ? y : y - 399) / 400;
    unsigned yoe = (unsigned)(y - era * 400);
    unsigned mp = (month > 2) ? month - 3 : month + 9; /* March = 0 */
    unsigned doy = (153 * mp + 2) / 5 + day - 1;
    unsigned doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;

    return (int64_t)era * 146097 + (int64_t)doe - 719468;
}

bool car_gps_decode_time(const uint8_t *d, size_t len, int64_t *utc_s)
{
    if (d == NULL || len < 6 || (d[3] & 0x20) != 0 || (d[4] & 0x40) != 0 ||
        (d[5] & 0x40) != 0)
    {
        return false;
    }

    unsigned month = d[1] & 0x0F, day = d[2] & 0x1F;
    unsigned hour = d[3] & 0x1F, min = d[4] & 0x3F, sec = d[5] & 0x3F;

    if (month < 1 || month > 12 || day < 1 || day > 31 || hour > 23 ||
        min > 59 || sec > 59)
    {
        return false;
    }

    *utc_s = car_gps_days_from_civil(2000 + d[0], month, day) * 86400 +
             (int64_t)hour * 3600 + min * 60 + sec;
    return true;
}

bool car_gps_decode_elev_heading(const uint8_t *d, size_t len,
                                 car_gps_eh_t *out)
{
    memset(out, 0, sizeof(*out));

    if (d == NULL || len < 8)
    {
        return false;
    }

    uint32_t hdg = ((uint32_t)(d[0] & 0x0F) << 8) | d[1];
    uint32_t dop = ((uint32_t)(d[2] & 0x03) << 8) | d[3];
    uint32_t elv = ((uint32_t)(d[5] & 0x1F) << 16) | ((uint32_t)d[6] << 8) |
                   d[7];

    out->has_heading = (d[5] & 0x80) == 0 && hdg < 3600;
    out->heading_deg = out->has_heading ? hdg * 0.1 : 0.0;
    out->has_dop = (d[0] & 0x10) == 0;
    out->dop = out->has_dop ? dop * 0.1 : 0.0;
    out->has_speed = (d[5] & 0x40) == 0;
    out->speed_kmph = out->has_speed ? (double)d[4] : 0.0;
    out->has_altitude = (d[5] & 0x20) == 0;
    out->altitude_m = out->has_altitude ? elv / 100.0 - 1000.0 : 0.0;
    return true;
}

bool car_gps_core_feed(car_gps_state_t *st, car_gps_stats_t *stats,
                       uint32_t frame_id, bool extended, const uint8_t *d,
                       size_t len, int64_t now_ms)
{
    car_gps_kind_t kind = car_gps_kind(frame_id, extended);
    bool ok = false;
    bool fix = false;

    if (kind == CAR_GPS_NONE)
    {
        return false;
    }

    stats->frames++;

    if (kind == CAR_GPS_POSITION)
    {
        ok = car_gps_decode_position(d, len, &st->lat, &st->lon);

        if (ok)
        {
            st->pos_ms = now_ms;
            stats->positions++;
            fix = true;
        }
    }
    else if (kind == CAR_GPS_TIME)
    {
        ok = car_gps_decode_time(d, len, &st->utc_s);
        st->time_ms = ok ? now_ms : st->time_ms;
    }
    else
    {
        car_gps_eh_t eh;

        ok = car_gps_decode_elev_heading(d, len, &eh);

        if (ok)
        {
            st->eh = eh;
            st->eh_ms = now_ms;
        }
    }

    if (!ok)
    {
        stats->refused++;
    }

    return fix;
}

static bool fresh(int64_t at_ms, int64_t now_ms)
{
    return at_ms > 0 && now_ms >= at_ms && now_ms - at_ms < CAR_GPS_LIVE_MS;
}

void car_gps_core_fix(const car_gps_state_t *st, int64_t now_ms,
                      car_gps_fix_t *out)
{
    memset(out, 0, sizeof(*out));

    if (!fresh(st->pos_ms, now_ms))
    {
        return;
    }

    out->valid = true;
    out->latitude = st->lat;
    out->longitude = st->lon;
    out->age_ms = (uint32_t)(now_ms - st->pos_ms);

    if (fresh(st->eh_ms, now_ms))
    {
        out->has_altitude = st->eh.has_altitude;
        out->altitude_m = st->eh.altitude_m;
        out->has_speed = st->eh.has_speed;
        out->speed_kmph = st->eh.speed_kmph;
        out->has_heading = st->eh.has_heading;
        out->heading_deg = st->eh.heading_deg;
        out->has_dop = st->eh.has_dop;
        out->dop = st->eh.dop;
    }

    if (fresh(st->time_ms, now_ms))
    {
        out->has_time = true;
        out->utc_s = st->utc_s;
    }
}
