# addon_manager host test

Unity tests of the engine's pure parts: `addon_manifest.c` (the manifest
and its JSON scanner), `addon_core.c` (the PSRAM meter, the CPU window,
the crash limit, the event-key pool, the names), `addon_timer.c` (the
timer wheel), and since 2026-12-18 `addon_logger_core.c` and
`addon_sd_core.c` (the `logger` and `sd` permissions' rules), and
`addon_settings_check.c` (settings on install and uninstall, 2026-12-18; the route and verdict of `GET /api/addons/<id>/ui`, 2026-12-28). The VM, the
task and the HTTP route are glue and run on the device.

Run:

```
.\test.ps1 host addon_manager
```

or by hand:

```
idf.py --preview set-target linux
idf.py build
./build/addon_manager_host_test.elf
```

Expected output (the tail):

```
./main/test_main.c:...:test_manifest_full:PASS
./main/test_main.c:...:test_manifest_defaults:PASS
./main/test_main.c:...:test_manifest_unknown_keys_skipped:PASS
./main/test_main.c:...:test_manifest_escapes:PASS
./main/test_main.c:...:test_manifest_refusals:PASS
./main/test_main.c:...:test_manifest_malformed:PASS
./main/test_main.c:...:test_manifest_limits:PASS
./main/test_main.c:...:test_names:PASS
./main/test_main.c:...:test_mem_meter:PASS
./main/test_main.c:...:test_cpu_limits_and_window:PASS
./main/test_main.c:...:test_crash_limit:PASS
./main/test_main.c:...:test_key_pool:PASS
./main/test_main.c:...:test_emit_rate:PASS
./main/test_main.c:...:test_timers_order_and_ties:PASS
./main/test_main.c:...:test_timers_periodic:PASS
./main/test_main.c:...:test_timers_cancel_and_limits:PASS
./main/test_main.c:...:test_timers_ids:PASS

-----------------------
184 Tests 0 Failures 0 Ignored
OK
```
