# ble_manager: host unit suite

Compiles ONLY the pure layer (`ble_manager_pack.c`, `ble_manager_diag.c`,
`ble_manager_pairguard.c`, `ble_manager_scan_core.c`: no BT stack) on the IDF **linux** target. Runs on the bench Pi via `.\test.ps1 host ble_manager`.

## What is covered (80 tests)

- The central's pure rules (`test_central.c`, `test_central_data.c`,
  2026-12-30, 24 tests): see the Tests paragraph of `../README.md`.

- Legacy TX packing math: packets-needed round-up (partial packet costs
  one), zero-max guard.
- Fill/flush state machine: partial fill, fill across two input chunks with
  correct leftover, exact-boundary fill, byte order preserved; the chunks a
  unit of the data pipe needs.
- Identity derivations existing tools depend on: device name
  `WiC_<id>`, serial = name + 7 (incl. the too-short guard), TX-power
  clamp to the S3's -12..+9 3 dB steps.
- The settings words of v4: the connection profile, the PHY mask, the
  advertising mode; the stream channel's OUT-mode picker. The address
  words of v6 (unknown = public, the default).
- The place of a stream channel in the GATT table (2026-12-16): by its UUID,
  whatever the order the owners registered in, so a channel that is switched
  on moves none with a lower UUID.
- The session log lines (`test_diag.c`): the names of the disconnect
  reasons, the address and the connection window as text, the summary of a
  full session and of one in which nothing happened.
- The Bluetooth memory profile of v5 (`test_ram.c`, 2026-10-31): the
  profile words (unknown = lean, the default), the profile-to-controller
  mapping (full keeps the build's values, lean is the measured set, custom
  copies and clamps to the controller's ranges, 0 keeps scanning off), the
  validation rule (lean refuses extended advertising and a PHY other than
  1M with a reason naming the way out, a custom scan cache of 1..9 is
  refused, the other profiles keep every combination) and the v4 to v5
  migration verdict (a BLE 5 choice keeps Full, the 4.2 defaults take the
  schema default).
- The passkey rule and the pairing guard (`test_pairguard.c`, 2026-12-04,
  8 tests): a new passkey ends the stored pairings (the tag of another
  passkey, the factory one included, makes the bonds stale; the same
  passkey keeps them; a unit without a tag keeps them; neighbouring
  passkeys never share a tag and none has the tag 0); Bluetooth on with
  123456 is refused with words that name the
  way out, off with it and on with another number are accepted; the wait
  is none for two failures, 60 s for the third, fourfold from there and a
  day at most; a search of the passkey bit by bit (10 and 20 failures)
  takes more than 46 hours and more than 11 days; a failure counts, a
  success ends the row and the wait; the count is taken over from the
  record after a restart and its wait starts again in full; a record that
  is not valid (RTC memory after a power-on), one with a broken check word
  and one of another passkey count as empty, and the tag of a passkey is
  not the passkey; the count stops at its ceiling, and 7 days without a
  failure end the row.
- The pairing window (`test_pairguard.c`, 2026-12-05, 6 tests): the
  minutes of the setting as seconds, capped at an hour, and none with
  bonding off; which start opens pairing by itself (the first one with
  Bluetooth on, the one with a new passkey, every start without a window,
  none with "open pairing by itself" off); an opening lasts its time to
  the second and is closed after it; opening again starts the time anew
  and the owner's close ends it; the first pairing uses an opening up, a
  second one finds it closed; without a window an opening has no end and
  a pairing does not close it.
- The scan arbiter's judgement (`test_scan.c`, 2026-12-28, 12 tests): the
  defaults, the bounds of the interval and window, every refusal with its
  exact sentence and error code, the order of the checks, the controller's
  0.625 ms units; the stopping refusal, the host-error sentences and the
  generation word that keeps a late completion from ending a newer scan,
  the extended reports (legacy kept, incomplete and over 31 bytes dropped, an
  extended PDU's legacy type), the pace of the log lines and the restart delay.

## Expected result

```
37 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001 (`.\test.ps1 host ble_manager`).
