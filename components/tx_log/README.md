# tx_log (the transmit log)

## Summary

Private build (2026-12-07). A timestamped record of everything the firmware
puts toward the vehicle, kept across reboots (every wake from sleep is a
reboot), so a car fault hours later can be lined up with what the dongle
sent. It records:

- every byte written to the **OBD chip** (`kind=chip`, one line per command,
  put together up to CR/LF: writes arrive in pieces),
- every frame the **ESP32 CAN controller** accepted (`kind=can`),
- **notes** (`kind=note`): the node going normal / listen-only or changing
  bitrate, boot reason, clock valid, CAN counter snapshots, battery volts,
  sleep and restart.

The component knows nothing of `obd_chip` or `can_manager`: the composition
root (`main/main_txlog.c`) hands their hooks to `tx_log_*`.

## Line format

`<uptime_ms>,<epoch_ms or empty>,<task>,<kind>,<payload>`

- `task` = `pcTaskGetName(NULL)` of the caller (the source tag: `autopid`,
  `apid_dtc`, `obd_chip_rx`, `httpd`, `esp_timer`, ...), cut to 12 characters.
  A chip line carries the task and time of its FIRST byte.
- `epoch_ms` only once the wall clock is valid (`tx_log_set_clock_valid`);
  the `note clock valid` line maps the earlier uptime-only lines.
- `chip` payload: the command (`ATSH7E4`, `22432D`); non-printable bytes as
  `\xNN`, a line over 96 characters is cut and ends in `...`.
- `can` payload: `<id> <dlc> <data bytes>`; extended ids are 8 hex digits
  with an `x` suffix, a remote frame has an `r` suffix and no data.

```
84213,,autopid,chip,ATSH7E4
84259,,autopid,can,7E4 8 02 01 0C 00 00 00 00 00
85001,1765000085001,esp_timer,note,can node normal 500kbps (tx open)
```

## Where it lives

- **RAM:** a 64 KB text ring in PSRAM (the oldest whole lines drop first).
- **SD card:** `/sd/txlog/tx_<boot>_<part>.csv`, one file per boot, a new
  part at 768 KB, the oldest files deleted past 60 (45 MB at most). A writer
  task (priority 1) appends the new lines every 10 s or at 8 KB pending,
  open - write - fsync - close each time, so the file is always
  downloadable (`GET /api/fs/download?path=/sd/txlog/<name>`; browse with
  `/api/fs`). Without a card the ring keeps the lines and one W line says so.
- `tx_log_flush(timeout_ms)` appends at once (sleep prepare, planned
  restart).

## API

| Call | Use |
|---|---|
| `tx_log_init(boot_id)` | ring + writer task |
| `tx_log_chip_bytes(data, len)` | the `obd_uart_set_tx_hook` shape |
| `tx_log_can_frame(id, ext, rtr, dlc, data)` | the `can_manager_set_tx_hook` shape |
| `tx_log_note(fmt, ...)`, `tx_log_note_text(text)` | free-form line; the latter is the `can_manager_set_note_hook` shape |
| `tx_log_set_clock_valid(bool)` | epoch field on |
| `tx_log_flush(timeout_ms)` | write to the card now |
| `tx_log_read(out, cap, &cursor)` | whole lines from a cursor (start at 0) |
| `tx_log_clear()` | hide the ring's lines from reads (files stay) |
| `tx_log_get_stats(&s)` | lines, dropped, lock drops, pending, written, errors |
| `tx_log_register_http()` | `GET` / `DELETE /api/txlog` |

All task context only (never an ISR). A hook waits at most 20 ms for the ring
lock and drops the line (counted) rather than stall a sender.

## HTTP

- `GET /api/txlog` - the ring as `text/plain`, chunked. `?since=<uptime_ms>`
  keeps the lines at or after that uptime.
- `DELETE /api/txlog` - hide the ring's lines; the SD files are not touched
  and lines not yet on the card still go there.

## Hooks in other components (2026-12-07)

- `obd_chip`: `obd_uart_set_tx_hook()`, called in `obd_uart_write()` under
  the UART write lock with the bytes as queued.
- `can_manager`: `can_manager_set_tx_hook()` (in `can_core_transmit()`, only
  for a frame the driver accepted; the driver's own retries in the TX-done
  ISR are not reported, the counters snapshots cover them) and
  `can_manager_set_note_hook()` (`link_apply`: node normal / listen-only at
  a bitrate; `can_core_init`).

## Memory (estimates, not measured)

PSRAM: 64 KB ring + 2 KB HTTP chunks. Internal: writer task stack 6 KB, a
1 KB DMA drain buffer, about 200 B of line state and two FreeRTOS objects;
the glue task in `main/` adds a 4 KB stack.

## Tests

Host (`host_test/`, 37 tests): chip bytes into lines (command, rest and a
lone CR in separate writes; CRLF; several commands in one write; empty lines;
first-byte time and task; another task ends a pending line; flush; a line cut
at 96 characters and exactly 96; a cut never splits an escape; the line after
a cut is whole; non-printables as `\xNN`; task name cut / cleaned /
defaulted), CAN frame text (standard, low id, extended, remote, every dlc
0..8, dlc clamped, a small buffer), line format (with and without epoch,
newlines in a payload, a cut line keeps its newline, `since` filter), the text
ring (read, wrap with whole lines, drop-oldest count, a cursor behind the
start, small reads, a cap below one line, refused lines, pending and a cursor
past the end), and the file rules (name, our names only, pruning order and
bounds, the rotation decision).
