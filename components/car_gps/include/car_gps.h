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
 * @file car_gps.h
 * @brief The car's own GPS as a fix source (2026-11-26): the position,
 *        time and elevation/heading frames a car's telematics module
 *        broadcasts, decoded into a fix. First and only decoder: GM's
 *        GMLAN frames (OnStar on the single-wire bus of a 2012 Volt;
 *        opendbc gm_global_a_lowspeed_1818125: GPS_Date_and_Time_LS,
 *        GPS_Geographical_Position_LS, GPS_Elevation_and_Heading_LS).
 *
 * The component listens to nothing itself: frames are handed in with
 * car_gps_feed(), whose signature is AutoPID's frame tap
 * (autopid_set_frame_tap), so main wires the two together and the frames
 * come from whatever AutoPID already listens to (a CAN filter's window,
 * the chip parked on a second bus, the CAN controller). No filter for the
 * GPS frames = no fix: there is no setting. main publishes each fix as
 * the gps_* AutoPID values and serves it behind GET /api/gps (and so HA's
 * device_tracker) when no USB receiver or ESPNetLink dongle has one.
 *
 * Positions are never logged, at any level.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** A position older than this is no live fix (the car's frames come in
 *  AutoPID's time slices while it drives, seconds apart; a USB receiver's
 *  limit is 20 s) */
#define CAR_GPS_LIVE_MS 60000

/** A fix from the car. The optional fields come from the elevation and
 *  heading frame when one came within CAR_GPS_LIVE_MS of the position. */
typedef struct
{
    bool     valid;          /**< A live fix (position within the limit)  */
    double   latitude;       /**< Degrees, -90..90                        */
    double   longitude;      /**< Degrees, -180..180                      */
    bool     has_altitude;
    double   altitude_m;     /**< Metres above sea level                  */
    bool     has_speed;
    double   speed_kmph;     /**< Ground speed the GPS computed, km/h     */
    bool     has_heading;
    double   heading_deg;    /**< 0..359.9                                */
    bool     has_dop;
    double   dop;            /**< Dilution of precision                   */
    bool     has_time;
    int64_t  utc_s;          /**< The last GPS time, Unix seconds (UTC)   */
    uint32_t age_ms;         /**< Age of the position                     */
} car_gps_fix_t;

/** Counters since boot. */
typedef struct
{
    uint32_t frames;         /**< GPS frames handed in                    */
    uint32_t positions;      /**< positions decoded (each one a new fix)  */
    uint32_t refused;        /**< flagged invalid, out of range or short  */
} car_gps_stats_t;

/** The log descriptor. No settings, no task, no allocation. */
esp_err_t car_gps_init(void);
/** Frames are taken from here on. */
esp_err_t car_gps_start(void);
/** Frames are ignored from here on; the last fix ages out. */
esp_err_t car_gps_stop(void);

/**
 * One CAN frame (@p data = its data bytes). Anything that is not a GPS
 * frame is ignored at once, so it may be handed every frame. Called from
 * AutoPID's poller task: never blocks, never logs a position.
 */
void car_gps_feed(uint32_t frame_id, bool extended, const uint8_t *data,
                  size_t len);

/** The fix now (cache read). @p out->valid false = none live.
 *  ESP_ERR_NOT_FOUND without a live fix, ESP_ERR_INVALID_ARG on NULL. */
esp_err_t car_gps_get(car_gps_fix_t *out);

/** Called after each new position, in car_gps_feed()'s context, with the
 *  whole fix: must not block or touch storage. ONE sink; NULL unregisters. */
typedef void (*car_gps_sink_t)(const car_gps_fix_t *fix);
void car_gps_set_sink(car_gps_sink_t sink);

void car_gps_get_stats(car_gps_stats_t *out);

#ifdef __cplusplus
}
#endif
