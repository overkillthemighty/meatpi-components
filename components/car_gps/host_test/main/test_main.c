/**
 * @file test_main.c
 * @brief Host tests for car_gps' pure core (2026-11-26): which frame an id
 *        is, the position / time / elevation-and-heading decoders, and the
 *        fix built from them. Positions are public landmarks, encoded by
 *        an independent script (not this decoder); the time frame is one
 *        read on a 2012 Volt (2026-11-25). Expected: 9 Tests 0 Failures.
 */
#include <string.h>

#include "unity.h"

#include "car_gps_private.h"

#define ID_TIME 0x102A8097u /* OnStar (0x97) on a 2012 Volt's single-wire */
#define ID_POS  0x102AA097u
#define ID_EH   0x102AC097u
#define MAS     (1.0 / 3600000.0) /* one milliarcsecond in degrees */

void setUp(void)
{
}

void tearDown(void)
{
}

static void test_kind_by_parameter_whoever_sends(void)
{
    TEST_ASSERT_EQUAL(CAR_GPS_TIME, car_gps_kind(ID_TIME, true));
    TEST_ASSERT_EQUAL(CAR_GPS_POSITION, car_gps_kind(ID_POS, true));
    TEST_ASSERT_EQUAL(CAR_GPS_ELEV_HDG, car_gps_kind(ID_EH, true));

    /* another sender, another priority: the parameter decides */
    TEST_ASSERT_EQUAL(CAR_GPS_POSITION, car_gps_kind(0x082AA011u, true));

    /* neighbours, an 11-bit id, the lock-state frame */
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(0x102A6097u, true));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(0x102AE097u, true));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(0x2AAu, false));
    TEST_ASSERT_EQUAL(CAR_GPS_NONE, car_gps_kind(0x10718040u, true));
}

static void test_position_both_signs(void)
{
    /* Statue of Liberty 40.689247, -74.044502 */
    const uint8_t liberty[] = { 0x08, 0xBB, 0x20, 0x89, 0x70, 0x1C, 0x9D, 0x31 };
    /* Sydney Opera House -33.856784, 151.215297 */
    const uint8_t opera[] = { 0x38, 0xBC, 0x30, 0xFA, 0x20, 0x72, 0x81, 0x1D };
    /* Greenwich 51.477928, -0.001545: a negative longitude near zero */
    const uint8_t greenwich[] = { 0x0B, 0x0B, 0xC4, 0x5D, 0x7F, 0xFF, 0xEA, 0x46 };
    double lat, lon;

    TEST_ASSERT_TRUE(car_gps_decode_position(liberty, 8, &lat, &lon));
    TEST_ASSERT_DOUBLE_WITHIN(MAS, 146481289 * MAS, lat);
    TEST_ASSERT_DOUBLE_WITHIN(MAS, -266560207 * MAS, lon);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 40.689247, lat);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -74.044502, lon);

    TEST_ASSERT_TRUE(car_gps_decode_position(opera, 8, &lat, &lon));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -33.856784, lat);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 151.215297, lon);

    TEST_ASSERT_TRUE(car_gps_decode_position(greenwich, 8, &lat, &lon));
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 51.477928, lat);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -0.001545, lon);
}

static void test_position_refused(void)
{
    const uint8_t ok[] = { 0x08, 0xBB, 0x20, 0x89, 0x70, 0x1C, 0x9D, 0x31 };
    uint8_t d[8];
    double lat = 1.5, lon = 2.5;

    /* each invalid flag alone */
    memcpy(d, ok, 8);
    d[0] |= 0x40;
    TEST_ASSERT_FALSE(car_gps_decode_position(d, 8, &lat, &lon));
    memcpy(d, ok, 8);
    d[4] |= 0x80;
    TEST_ASSERT_FALSE(car_gps_decode_position(d, 8, &lat, &lon));

    /* short, nothing at all, and 0/0 */
    TEST_ASSERT_FALSE(car_gps_decode_position(ok, 7, &lat, &lon));
    TEST_ASSERT_FALSE(car_gps_decode_position(NULL, 8, &lat, &lon));
    memset(d, 0, sizeof(d));
    TEST_ASSERT_FALSE(car_gps_decode_position(d, 8, &lat, &lon));

    /* beyond the poles: the 30-bit field holds up to 149 degrees */
    const uint8_t north[] = { 0x1F, 0xFF, 0xFF, 0xFF, 0x00, 0x00, 0x00, 0x01 };

    TEST_ASSERT_FALSE(car_gps_decode_position(north, 8, &lat, &lon));

    /* a refused frame leaves the outputs alone */
    TEST_ASSERT_EQUAL_DOUBLE(1.5, lat);
    TEST_ASSERT_EQUAL_DOUBLE(2.5, lon);
}

static void test_time_from_the_car(void)
{
    /* read on a 2012 Volt: 2026-11-25 19:11:07 UTC */
    const uint8_t car[] = { 0x1A, 0x0B, 0x19, 0x13, 0x0B, 0x07 };
    int64_t t = 0;

    TEST_ASSERT_TRUE(car_gps_decode_time(car, 6, &t));
    TEST_ASSERT_EQUAL_INT64(1795633867LL, t);

    /* bits above each field are not part of it */
    const uint8_t high[] = { 0x1A, 0xFB, 0xF9, 0x93, 0x8B, 0x87 };

    TEST_ASSERT_TRUE(car_gps_decode_time(high, 6, &t));
    TEST_ASSERT_EQUAL_INT64(1795633867LL, t);
}

static void test_time_refused(void)
{
    const uint8_t ok[] = { 0x1A, 0x0B, 0x19, 0x13, 0x0B, 0x07 };
    uint8_t d[6];
    int64_t t = 42;

    memcpy(d, ok, 6);
    d[3] |= 0x20;   /* hour invalid   */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    memcpy(d, ok, 6);
    d[4] |= 0x40;   /* minute invalid */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    memcpy(d, ok, 6);
    d[5] |= 0x40;   /* second invalid */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    memcpy(d, ok, 6);
    d[1] = 0x00;    /* month 0        */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    memcpy(d, ok, 6);
    d[2] = 0x00;    /* day 0          */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    memcpy(d, ok, 6);
    d[3] = 0x18;    /* hour 24        */
    TEST_ASSERT_FALSE(car_gps_decode_time(d, 6, &t));
    TEST_ASSERT_FALSE(car_gps_decode_time(ok, 5, &t));
    TEST_ASSERT_EQUAL_INT64(42, t);
}

static void test_days_from_civil(void)
{
    TEST_ASSERT_EQUAL_INT64(0, car_gps_days_from_civil(1970, 1, 1));
    TEST_ASSERT_EQUAL_INT64(11017, car_gps_days_from_civil(2000, 3, 1));
    TEST_ASSERT_EQUAL_INT64(19782, car_gps_days_from_civil(2024, 2, 29));
    TEST_ASSERT_EQUAL_INT64(19783, car_gps_days_from_civil(2024, 3, 1));
}

static void test_elevation_heading(void)
{
    /* heading 271.3, DOP 1.2, 88 km/h, 1325.47 m */
    const uint8_t a[] = { 0x0A, 0x99, 0x00, 0x0C, 0x58, 0x03, 0x8C, 0x63 };
    /* heading 5.0, DOP 0.9, standing, -12.34 m (below sea level) */
    const uint8_t b[] = { 0x00, 0x32, 0x00, 0x09, 0x00, 0x01, 0x81, 0xCE };
    car_gps_eh_t eh;

    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(a, 8, &eh));
    TEST_ASSERT_TRUE(eh.has_heading && eh.has_dop && eh.has_speed &&
                     eh.has_altitude);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 271.3, eh.heading_deg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1.2, eh.dop);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 88.0, eh.speed_kmph);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 1325.47, eh.altitude_m);

    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(b, 8, &eh));
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 5.0, eh.heading_deg);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 0.0, eh.speed_kmph);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, -12.34, eh.altitude_m);

    /* each flag takes its own field only */
    uint8_t d[8];

    memcpy(d, a, 8);
    d[5] |= 0x80;
    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(d, 8, &eh));
    TEST_ASSERT_FALSE(eh.has_heading);
    TEST_ASSERT_TRUE(eh.has_speed && eh.has_altitude && eh.has_dop);
    memcpy(d, a, 8);
    d[5] |= 0x40;
    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(d, 8, &eh));
    TEST_ASSERT_FALSE(eh.has_speed);
    TEST_ASSERT_TRUE(eh.has_heading);
    memcpy(d, a, 8);
    d[5] |= 0x20;
    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(d, 8, &eh));
    TEST_ASSERT_FALSE(eh.has_altitude);
    memcpy(d, a, 8);
    d[0] |= 0x10;
    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(d, 8, &eh));
    TEST_ASSERT_FALSE(eh.has_dop);
    TEST_ASSERT_DOUBLE_WITHIN(1e-9, 271.3, eh.heading_deg);

    /* a heading of 360.0 or more is no heading; short is nothing */
    memcpy(d, a, 8);
    d[0] = 0x0E;
    d[1] = 0x10;    /* 3600 = 360.0 */
    TEST_ASSERT_TRUE(car_gps_decode_elev_heading(d, 8, &eh));
    TEST_ASSERT_FALSE(eh.has_heading);
    TEST_ASSERT_FALSE(car_gps_decode_elev_heading(a, 7, &eh));
    TEST_ASSERT_FALSE(eh.has_heading || eh.has_speed || eh.has_altitude);
}

static void test_fix_from_the_frames(void)
{
    const uint8_t pos[] = { 0x08, 0xBB, 0x20, 0x89, 0x70, 0x1C, 0x9D, 0x31 };
    const uint8_t eh[] = { 0x0A, 0x99, 0x00, 0x0C, 0x58, 0x03, 0x8C, 0x63 };
    const uint8_t tm[] = { 0x1A, 0x0B, 0x19, 0x13, 0x0B, 0x07 };
    car_gps_state_t st;
    car_gps_stats_t stats;
    car_gps_fix_t fix;

    memset(&st, 0, sizeof(st));
    memset(&stats, 0, sizeof(stats));

    /* nothing yet; time and heading alone make no fix */
    car_gps_core_fix(&st, 1000, &fix);
    TEST_ASSERT_FALSE(fix.valid);
    TEST_ASSERT_FALSE(car_gps_core_feed(&st, &stats, ID_TIME, true, tm, 6, 1000));
    TEST_ASSERT_FALSE(car_gps_core_feed(&st, &stats, ID_EH, true, eh, 8, 1100));
    car_gps_core_fix(&st, 1200, &fix);
    TEST_ASSERT_FALSE(fix.valid);

    /* the position makes it, with the rest attached */
    TEST_ASSERT_TRUE(car_gps_core_feed(&st, &stats, ID_POS, true, pos, 8, 1200));
    car_gps_core_fix(&st, 1500, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, 40.689247, fix.latitude);
    TEST_ASSERT_EQUAL_UINT32(300, fix.age_ms);
    TEST_ASSERT_TRUE(fix.has_heading && fix.has_speed && fix.has_altitude);
    TEST_ASSERT_TRUE(fix.has_time);
    TEST_ASSERT_EQUAL_INT64(1795633867LL, fix.utc_s);

    /* a frame that is no GPS frame is not even counted */
    TEST_ASSERT_FALSE(car_gps_core_feed(&st, &stats, 0x10718040u, true, pos, 8,
                                        1600));
    TEST_ASSERT_EQUAL_UINT32(3, stats.frames);
    TEST_ASSERT_EQUAL_UINT32(1, stats.positions);
    TEST_ASSERT_EQUAL_UINT32(0, stats.refused);

    /* a refused position keeps the last good one and is counted */
    uint8_t bad[8];

    memcpy(bad, pos, 8);
    bad[0] |= 0x40;
    TEST_ASSERT_FALSE(car_gps_core_feed(&st, &stats, ID_POS, true, bad, 8, 1700));
    TEST_ASSERT_EQUAL_UINT32(1, stats.refused);
    car_gps_core_fix(&st, 1700, &fix);
    TEST_ASSERT_DOUBLE_WITHIN(1e-6, -74.044502, fix.longitude);
    TEST_ASSERT_EQUAL_UINT32(500, fix.age_ms);
}

static void test_fix_ages_out(void)
{
    const uint8_t pos[] = { 0x08, 0xBB, 0x20, 0x89, 0x70, 0x1C, 0x9D, 0x31 };
    const uint8_t eh[] = { 0x0A, 0x99, 0x00, 0x0C, 0x58, 0x03, 0x8C, 0x63 };
    car_gps_state_t st;
    car_gps_stats_t stats;
    car_gps_fix_t fix;

    memset(&st, 0, sizeof(st));
    memset(&stats, 0, sizeof(stats));
    (void)car_gps_core_feed(&st, &stats, ID_EH, true, eh, 8, 1000);
    (void)car_gps_core_feed(&st, &stats, ID_POS, true, pos, 8, 50000);

    /* the heading is older than the limit by then: the position stands
       without it */
    car_gps_core_fix(&st, 61000, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    TEST_ASSERT_FALSE(fix.has_heading || fix.has_speed || fix.has_altitude);
    TEST_ASSERT_FALSE(fix.has_time);

    /* the position itself ages out at the limit */
    car_gps_core_fix(&st, 50000 + CAR_GPS_LIVE_MS - 1, &fix);
    TEST_ASSERT_TRUE(fix.valid);
    car_gps_core_fix(&st, 50000 + CAR_GPS_LIVE_MS, &fix);
    TEST_ASSERT_FALSE(fix.valid);
    TEST_ASSERT_EQUAL_DOUBLE(0.0, fix.latitude);
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_kind_by_parameter_whoever_sends);
    RUN_TEST(test_position_both_signs);
    RUN_TEST(test_position_refused);
    RUN_TEST(test_time_from_the_car);
    RUN_TEST(test_time_refused);
    RUN_TEST(test_days_from_civil);
    RUN_TEST(test_elevation_heading);
    RUN_TEST(test_fix_from_the_frames);
    RUN_TEST(test_fix_ages_out);
    UNITY_END();
}
