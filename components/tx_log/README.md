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
85001,1765000085001,esp_timer,note,can node normal 500kbps (tx opening)
```

## Where it lives

- **RAM:** a 64 KB text ring in PSRAM (the oldest whole lines drop first).
- **SD card:** `/sd/txlog/tx_<id 6 digits>_<part 2 digits>.csv`, one id per
  boot, a new part at 768 KB, a new id after part 99, the oldest files
  deleted past 60 (45 MB at most). A writer task (priority 1) appends the new
  lines every 10 s, or at once when 8 KB are pending (the ring wakes it),
  open - write - fsync - close each time, so the file is always
  downloadable (`GET /api/fs/download?path=/sd/txlog/<name>`; browse with
  `/api/fs`). Without a card the ring keeps the lines and one W line says so.
- **The id is a run counter on the card:** `/sd/txlog/next_id` (text) is
  read, and written back as id + 1 with an fsync, when the writer first opens
  a file in a boot. The restart tracker's boot number is NOT used: it lives
  in NOINIT RAM and restarts at 1 after a power cycle. A missing counter
  means one above the highest id among the files found (1 on a new card); a
  stale counter is lifted above the files.
- **Pruning** runs BEFORE a new file is created, deletes the oldest id first
  and never a file of the boot being written.
- **A write error** closes the file, notes `txlog write error`, and the next
  attempt goes to a new part (a fragment is never continued). A card that
  fails is retried every 30 s, not every second.
- **A busy bus** cannot outrun the card silently: lines pushed out of the
  ring before the writer had them are counted (`lost_lines`) and the file
  gets `txlog lost <n> lines` at the gap. `main_txlog` writes a `txlog
  health` note (lost, lock drops, ring drops, write errors) when one moves.
- `tx_log_flush(timeout_ms)` appends at once and waits until the writer
  finished a pass that began after the call (a sequence number, so a late
  finish cannot satisfy a later caller). `tx_log_suspend_files(timeout_ms)`
  flushes and then keeps the writer off `/sd` (the writer holds a mutex
  around each open / write / close): the sleep path calls it right before
  the card is unmounted; the planned-restart hook uses it too.
- A lone space written to the chip (the monitor stop: SPACE, never CR) is
  logged at once as `<space: monitor stop>`; the chip's pin sequence also
  writes a lone space, and is logged the same way.

## API

| Call | Use |
|---|---|
| `tx_log_init()` | ring + writer task |
| `tx_log_chip_bytes(data, len)` | the `obd_uart_set_tx_hook` shape |
| `tx_log_can_frame(id, ext, rtr, dlc, data)` | the `can_manager_set_tx_hook` shape |
| `tx_log_note(fmt, ...)` | free-form line |
| `tx_log_note_text(text)` | the `can_manager_set_note_hook` shape |
| `tx_log_set_clock_valid(bool)` | epoch field on |
| `tx_log_flush(timeout_ms)` | write to the card now |
| `tx_log_suspend_files(ms)` / `tx_log_resume_files()` | flush, then keep the writer off `/sd` |
| `tx_log_read(out, cap, &cursor)` | whole lines from a cursor (start at 0) |
| `tx_log_clear()` | hide the ring's lines from reads (files stay) |
| `tx_log_get_stats(&s)` | lines, dropped, lost, lock drops, pending, written, errors |
| `tx_log_register_http()` | `GET` / `DELETE /api/txlog` |

All task context only (never an ISR). A hook waits at most 20 ms for the ring
lock and drops the line (counted) rather than stall a sender. The hooks format
into static buffers under that lock, so a sender's stack carries no line
buffer (hand-rolled number formatting on the hot path; only `tx_log_note`
uses `vsnprintf`).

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
  a bitrate, written BEFORE the TX gate opens; a failed node restart; `can_core_init`;
  `can_core_quiesce`).

## Memory (estimates, not measured)

PSRAM: 64 KB ring + 2 KB HTTP chunks. Internal: writer task stack 6 KB, a
1 KB DMA drain buffer, about 200 B of line state and two FreeRTOS objects;
the glue task in `main/` adds a 4 KB stack.

## Tests

Host (`host_test/`, 46 tests): chip bytes into lines (command, rest and a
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
bounds, the rotation decision), the id choice (new card, no counter, counter
ahead, stale counter, wrap, a counter out of the key range), the prune
selection (the current boot is never a victim even when its id is the lowest, nor any of its parts), lines lost
before the writer had them (counted, cleared, not counted once on the card),
the lone-space monitor stop, and decimal formatting.
