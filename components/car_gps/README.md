# car_gps

## Summary

The car's own GPS as a fix source (2026-11-26), beside a USB receiver and
the ESPNetLink dongle (`usb_acm_cli`, `espnetlink_link`). A car's
telematics module broadcasts its GPS fix on the car's network; this
component decodes those frames into a fix. The first and only decoder is
GM's GMLAN set, which OnStar sends about once a second on the single-wire
bus of a 2012 Chevrolet Volt while the car is on (opendbc
`gm_global_a_lowspeed_1818125`):

| Parameter (id bits 25..13) | Message | Bytes | What |
|---|---|---|---|
| `0x154` | GPS_Date_and_Time_LS | 6 | UTC date and time |
| `0x155` | GPS_Geographical_Position_LS | 8 | latitude, longitude (milliarcseconds, signed) |
| `0x156` | GPS_Elevation_and_Heading_LS | 8 | heading, dilution of precision, speed, elevation |

A frame is told by its parameter, whoever sends it (OnStar is `0x97`:
`0x102A8097`, `0x102AA097`, `0x102AC097`). Position and time were verified
on the car (2026-11-25); the elevation/heading layout is the DBC's, worked
out to bytes in `car_gps_private.h`.

The component listens to nothing itself. Frames come in through
`car_gps_feed()`, whose signature is AutoPID's frame tap
(`autopid_set_frame_tap()`), so main wires the two and the frames come
from whatever AutoPID already listens to: a CAN filter's window, the chip
parked on a second bus, the CAN controller. **A fix exists only where the
AutoPID table has a filter per GPS frame** (no parameters needed: a
filter with none catches its frame for the tap alone). There is no
setting; no filters, no fix.

main publishes each fix as the AutoPID values `gps_latitude`,
`gps_longitude`, and, when the car sent them, `gps_altitude`, `gps_speed`
and `gps_heading`: the HA push, MQTT, the dashboard, the data_logger's
GPX track, ABRP and event rules see them as they see a receiver's. It
also serves the fix behind `GET /api/gps`, and so HA's `device_tracker`,
when neither a USB receiver nor the dongle has a live one: theirs win.

A position older than `CAR_GPS_LIVE_MS` (60 s) is no live fix: the car's
frames come in AutoPID's time slices while it drives, seconds apart (a
USB receiver's limit is 20 s). OnStar sends nothing while the car is off,
so a parked car's last position stays in AutoPID's cache as the last
known one.

**Privacy:** a position is never logged, at any level. One I line marks
the first fix after boot, with the frame's id only.

## API

| Function | What |
|---|---|
| `car_gps_init()` | registers the log descriptor; no settings, no task, no allocation |
| `car_gps_start()` / `car_gps_stop()` | frames are taken / ignored |
| `car_gps_feed(id, ext, data, len)` | one CAN frame; anything not a GPS frame is ignored at once. AutoPID's poller task: never blocks |
| `car_gps_get(&fix)` | the fix now (cache read); `ESP_ERR_NOT_FOUND` without a live one |
| `car_gps_set_sink(fn)` | one sink, called after each new position with the whole fix |
| `car_gps_get_stats(&st)` | `frames`, `positions`, `refused` since boot |

`car_gps_fix_t`: `valid`, `latitude`, `longitude`, `age_ms`, and with a
`has_` flag each: `altitude_m`, `speed_kmph`, `heading_deg`, `dop`,
`utc_s` (the last GPS time, Unix seconds).

## Dependencies

`PRIV_REQUIRES esp_timer log_manager`. No other component's header. Init
after `log_manager`; main starts it before it wires the GPS glue
(`main_glue_wire_gps()`).

## Settings

None.

## Memory footprint

Measured 2026-11-26 (`idf.py size-components`, ESP-IDF 6.1, the WiCAN
Pro image):

| What | Where | Size |
|---|---|---|
| fix state and counters | PSRAM `.bss` | 124 B (measured) |
| spinlock, flags, sink pointer | internal `.data` + `.bss` | 6 + 8 B (measured) |
| code and constants | flash | 1,941 B + 8 B (measured) |
| task stacks | none | 0 |
| heap | none | 0 |

The decoder runs on AutoPID's poller task (its largest frame is a
`car_gps_fix_t`, about 112 B). The whole feature (this component, AutoPID's
frame tap, main's glue) measured +16 B internal RAM, +120 B PSRAM and
+2,804 B of image. No flash writes.

## Tests

`host_test/` (run: `.\test.ps1 host car_gps`, 9 tests): the frame kind by
parameter whoever sends it; positions in both hemispheres and a negative
longitude near 0 (public landmarks, encoded by an independent script);
every invalid flag, short frames, 0/0 and a latitude past the pole
refused; the time frame read on the car (2026-11-25 19:11:07 UTC) and the
bits above each field ignored; the civil-date arithmetic; the elevation
and heading frame with each of its four flags taking its own field only;
the fix built from the three frames and its 60 s limit.
