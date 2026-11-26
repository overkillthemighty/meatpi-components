# car_gps host test

Unity tests on the pure core (`car_gps_core.c`): which GPS frame a CAN id
is (by its GMLAN parameter, whoever sends it), the position decoder in
both hemispheres and with a negative longitude near 0, every invalid flag
and the frames refused (short, 0/0, past the pole), the time frame read on
a 2012 Volt and the bits above each field, the civil-date arithmetic, the
elevation and heading frame with each flag taking its own field, and the
fix built from the three frames with its 60 s limit.

Run on the bench Pi with the IDF linux target:

```
.\test.ps1 host car_gps
```

or by hand:

```
idf.py --preview set-target linux
idf.py build
./build/car_gps_host_test.elf
```

Expected output (the tail):

```
test_main.c:...:test_kind_by_parameter_whoever_sends:PASS
test_main.c:...:test_position_both_signs:PASS
test_main.c:...:test_position_refused:PASS
test_main.c:...:test_time_from_the_car:PASS
test_main.c:...:test_time_refused:PASS
test_main.c:...:test_days_from_civil:PASS
test_main.c:...:test_elevation_heading:PASS
test_main.c:...:test_fix_from_the_frames:PASS
test_main.c:...:test_fix_ages_out:PASS

-----------------------
9 Tests 0 Failures 0 Ignored
OK
```
