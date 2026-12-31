# usb_acm_cli

USB serial devices on the WiCAN's USB **host** port, over the CherryUSB host
stack: a plain USB GPS receiver, the ESPNetLink dongle's management console,
and since 2026-12-09 any device behind a CP210x USB-UART bridge. Overrides
the WEAK `usbh_cdc_acm_run/stop` hooks (and `usbh_cp210x_run/stop` when that
driver is built in) and runs one PSRAM-stacked RX task (its 2 KB
StreamBuffer storage is PSRAM too since 2026-09-22; the control block stays
internal) for whatever device binds.

Two switches and the order of the GPS sources, settings version 2
(2026-10-11, issue #978; `gps_sources` 2026-12-02, a new key with its
default: the version stays):

| Key | Default | What it does |
|---|---|---|
| `gps` | `true` | **Listen.** A device streaming NMEA 0183 (a u-blox receiver) is read from the moment it is plugged in; its fix feeds `GET /api/gps`, the autopid `gps_*` parameters and so Home Assistant, the destinations, the dashboard and the logger. Off: a receiver on the connector is ignored. |
| `console` | `false` | **Talk.** The ESPNetLink's own console over the cable: `POST /api/usb/acm/cmd`, the `acm` CLI, the bridge_manager endpoint `acm` (raw passthrough) and a `gps -p -j` poll every 5 s. Off: nothing is ever sent to the device, and the command route answers 409. Version 1 called this switch `enabled`; `on_migrate` carries the stored value over (`usb_acm_cli_migrate.c`, pure, host-tested). |
| `cli` | `true` | Register the `acm` console command (standard section 6b). |
| `gps_sources` | `"usb,link,car"` | **Which GPS, in order** (2026-12-02). `GET /api/gps` and the `gps_*` values take the first source of this list that has a live fix: `usb` (this component's cache: a receiver, or the dongle's console poll), `link` (the ESPNetLink over the network, `espnetlink_link`), `car` (the car's own, `car_gps`: a vehicle profile's `GPS_LAT` / `GPS_LON`). A source left out is never served. `"car,usb,link"` prefers the car; `"usb,link"` never uses it; `""` = no GPS at all. A list with another word, a word twice or an empty item is refused when saved (400 `gps_sources: unknown source "gnss" (usb, link, car)`). The web UI: the GPS card of the USB settings, a row a source with a checkbox and up / down. |

The reader runs while either switch is on, or while a claim (below)
exists. Why two keys and not one named
`enabled`: the web UI's generic settings form shows only a component's
`enabled` switch while that key is false, which would hide the GPS switch
exactly where a user looks (the All Settings page, the USB page's console
tab).

Surfaces:
- `GET /api/usb/acm` → `{"connected","reading","mode","nmea_sentences",
  "gps","console","port","dongle"}`: is a device bound, is it read, what it
  turned out to be (`console` / `nmea`), the two switches as applied, and
  (2026-12-09) the chip behind the port (`"cdc_acm"`, `"cp210x"`, or null
  when nothing is bound) and `dongle`: whether the bound device is the
  ESPNetLink (an Espressif-VID CDC-ACM device), the only one the dongle's
  commands go to: the firmware's `gps -p -j` poll and the web UI's `lte -j`
  poll. A user's own line through `POST /api/usb/acm/cmd` is still sent to
  whatever is bound.
- `POST /api/usb/acm/cmd` `{"cmd","timeout_ms"?}` → send one line, collect
  the reply until the device's `esp>` PROMPT (`{"ok","response",
  "connected"}`). `timeout_ms` (default 8000) is a cap, not a latency:
  collection returns the moment the prompt lands; a 2 s quiet window is the
  prompt-less fallback. **2026-07-13 fix**: the original 150 ms quiet-settle
  raced the echo→payload gap (the modem legs of `lte`/`gps` go silent >1 s
  mid-response) and returned just the echo: the web-UI ESPNetLink card's "no
  reply" bug. 409 `the ESPNetLink console is off` while `console` is false.
- `GET /api/gps`: the last fix in device-contract field names (speed m/s).
- a bridge_manager endpoint `acm` for raw passthrough (while `console` is on).

## GPS

ONE fix cache (`usb_acm_cli_poll.c`), two writers: the RX task (a receiver's
NMEA sentences as they arrive, `usb_acm_nmea.c`) and the console poll task
(the dongle's `gps -p -j` every 5 s, the legacy usb_host cadence, parsed by
`usb_acm_gps.c`; only while `console` is on, the bound device has not
spoken NMEA, and (2026-12-09) the device is an Espressif-VID CDC-ACM
device: the dongle's command is never written into another device's stream).
Two surfaces read the cache (never any ACM I/O):

- `GET /api/gps`.
- `usb_acm_cli_gps_get()`: for C consumers (the Home Assistant push's `gps`
  block). Since 2026-12-02 it walks the `gps_sources` order and serves the
  first live fix: this cache for `usb`, and the getters main registers
  with `usb_acm_cli_set_gps_source()` for `link` (`espnetlink_link_gps_get`:
  the WiFi-modem topology, dongle USB data cut and reached over its AP, has
  no console at all) and `car` (`car_gps`). `usb_acm_cli_gps_get_src()`
  also says which one; `GET /api/gps` carries it as `"source"` (`usb`,
  `link`, `car`) with a valid fix. `usb_acm_cli_set_gps_fallback()` is
  kept: it registers the `link` getter. The order's parse and the walk
  over it (`usb_acm_gps_order_first()`, 2026-12-11) are pure
  (`usb_acm_gps_order.c`, host-tested). The parser also accepts the dongle's HTTP `/api/gps`
  spelling (`latitude`/`longitude`) next to the console's `lat`/`lon`.

Each refresh also fires `usb_acm_cli_set_gps_sink()`: **main** wires it to
`autopid_publish_external()`, so a fix becomes first-class autopid
parameters (`gps_latitude`/`gps_longitude`/`gps_altitude`/`gps_speed`/
`gps_heading`/`gps_satellites`) and flows wherever autopid data goes: the
Home Assistant push (`autopid_data`), the data_logger, the dashboard, and
event rules, no GPS code in any of those. Only a LIVE fix is published; a
cached AGNSS position is never reported as current. A valid fix older than
20 s (the device gone, or quiet) reads as no fix.

The console is the attached device's OWN CLI (the espnetlink dongle's `esp>`
prompt: `ver`, `lte -s/-r/-o/-i`, `gps`, `speedtest`, ...), not raw AT.

## A plain USB GNSS receiver (NMEA, 2026-10-07)

A receiver such as the bench u-blox 7 (`1546:01a7`, CDC-ACM) streams NMEA
0183 by itself (RMC, GGA, GSA, GSV, GLL, VTG at 1 Hz) and understands no
console. The RX task feeds every chunk to `usb_acm_nmea.c` (pure,
host-tested: bytes in any chunking, a checksum-verified sentence out, a fix
out of every RMC with status A merged with the last GGA's satellites, HDOP
and altitude; an RMC with status V clears the fix). The first well-formed
sentence after an attach turns the console into a receiver
(`usb_acm_cli_mode()` "nmea"): the poll task sends nothing to it, and the
fix cache, `GET /api/gps`, the sink to autopid and the fallback rule are
exactly the dongle's. Since 2026-10-11 none of this needs a setting: `gps`
is on by default (issue #978: a receiver plugged in after setup met a bound
device nobody read, because the reader sat behind the console switch).
Who is on the connector (ids, class) is `usb_host_manager`'s `device`.

**Never bound: `303A:1001`**, an ESP32-S3's ROM/bootloader USB-Serial-JTAG
is on the pads for ~1.5 s after a power-on (the ESPNetLink's app detaches
it before its real `303A:4007` composite device enumerates). CherryUSB's
class match is class-only, so `usbh_cdc_acm_run` filters that VID/PID
itself: the DTR/RTS line sequence it would otherwise send is exactly what
resets the chip (2026-08-24).

## USB-UART bridges: CP210x (2026-12-09)

Many boards put a CP2102 between USB and their UART (the Heltec LoRa 32 V3
radio, older ESP32 dev kits, some GNSS modules), so they never bind as
CDC-ACM. With `CONFIG_CHERRYUSB_HOST_CP210X=y` CherryUSB's vendor driver
claims `10C4:EA60` and `usb_acm_cli_cp210x.c` hands the instance to the same
port as a CDC-ACM device: the RX task, the console route, the `acm` bridge
endpoint and the NMEA reader work unchanged. The port is a {chip, instance}
pair; only attach and the two bulk transfers ask which chip it is, and the
per-chip rules are pure (`usb_acm_port.c`, host-tested).

At attach: 115200 8N1, then DTR and RTS asserted together in ONE `SET_MHS`
request, which is what a PC's serial open does. On the usual ESP32
auto-reset circuit (DTR/RTS cross-wired to EN/IO0) equal lines leave the chip
running; driving them one at a time could reset it or hold it in its
bootloader. A bridge that refuses its line setup is still read (W line).

Without the Kconfig the file compiles to two stubs and nothing ever attaches
as CP210x. CH34x, FTDI and PL2303 drivers exist in CherryUSB too; each would
be one more back-end file in the same shape, not enabled.

A raw TCP route to the device is configuration only: a socket_manager
server bridged `<-raw->` to the `acm` endpoint (needs `console` on).

## The serial claim (2026-12-18)

One owner at a time can take the port for a protocol of its own (a
radio, a GPS puck's binary protocol, a modem, a Modbus adapter): the
add-on engine's `serial` binding is the first (owner `addon:<id>`, e.g. a
Meshtastic add-on). `usb_acm_cli.h`:

| Function | What |
|---|---|
| `usb_acm_cli_claim(owner, ops, ctx, idle_ms, vid, pid)` | take the port: `owner` 1 to 23 characters, `ops` its callbacks, `idle_ms` the quiet that marks a gap (0: none; 60000 at most), `vid`:`pid` the device it must be (0:0 any). The IDs are judged under the claim's lock, against the IDs set before a device is published, so a device bound meanwhile cannot pass as the one checked before: `ESP_ERR_NOT_FOUND` for another device. `ESP_ERR_INVALID_STATE` when another owner holds it (or before start), `ESP_ERR_NOT_SUPPORTED` while the `console` switch is on (the port is the ESPNetLink's console then) |
| `usb_acm_cli_release(owner)` | give it back. A barrier: once it returns, the owner's callbacks are never called again and none of its writes is still going out (it waits for one in flight). The reader parks again unless a switch wants it |
| `usb_acm_cli_line(owner, baud, bits, parity, stop, dtr, rts)` | CDC SET_LINE_CODING (on a CP210x: SET_LINE_CTL and the baud request), then DTR and RTS **in one request** (no half state for an ESP32's auto-reset circuit); `parity` `n o e m s`, `stop` 1, 2 or 15 (1.5) |
| `usb_acm_cli_write(owner, data, len, timeout_ms, &written)` | the owner's bytes, `timeout_ms` in all; `written` says how far it got |
| `usb_acm_cli_claimed_by(out, len)` | the owner's name, false when free |
| `usb_acm_cli_device(&dev)` | `present`, `vid`, `pid`, `attaches` (since boot), `kind` (`"cdc"` or `"cp210x"`) |

While a claim exists every chunk read goes to the owner alone: the NMEA
reader is paused, the request/response console gets nothing, and the
`acm` bridge endpoint refuses subscribers and sends. The RX task runs
whatever the two switches say. The owner's `rx(data, len, gap, dropped,
t_ms, ctx)` is called **on the RX task** and must not block; it returns
the bytes it took. `gap` (idle_ms or more of quiet before these bytes)
and `dropped` (bytes it did not take since the last call) are measured
there, as the bytes arrive (`usb_acm_claim_core.c`, pure): bytes that
waited in a queue never look like a quiet line. A quiet line with no
bytes at all is one call with `len` 0 and `gap` true, once per quiet
period, so the owner hears of it without a timer; the RX task polls a
quarter of `idle_ms` (10 to 200 ms) for it. `detached` and `attached`
tell the owner of its device going and coming (the claim stays until it
is released). No callback may call the claim functions: they run with
the claim's lock held.

Either chip (this fork, 2026-12-17): the claim is on the port, so a
CP210x bridge is claimed exactly like a CDC-ACM device. Its IDs are set
under the claim's lock before the device is published, `line()` goes to
the bound chip (`usb_acm_cli_port_line()`: CDC-ACM's two class requests,
or the CP210x back-end's `usb_acm_cli_cp210x_line()`), and the reads and
writes are the port's. CH34x, FTDI and PL2303 would each be one more
back-end in the same shape, not enabled.

**A claim for a VID:PID stays with that device (2026-12-30).** The claim
keeps the `vid`:`pid` it asked for (0:0: any device, as before). A device
bound after the claim that is not it (another dongle plugged in, a hub
swap) is not the owner's: its attach is not announced (`attached` is not
called), its bytes go to the NMEA reader and the console as if nothing were
claimed, and `usb_acm_cli_write()` and `usb_acm_cli_line()` answer
`ESP_ERR_NOT_FOUND` (the same word `usb_acm_cli_claim()` uses for another
device) while it is bound. When the claimed device comes back, `attached` is
called and the owner is served again. The detach of a device that was never
announced is not announced either. The rule is `usb_acm_ids_ok()`
(`usb_acm_claim_core.c`, pure, tested by `test_claim_ids_after_swap`); the
checks sit under the claim's lock in `usb_acm_cli_claim.c`.

**Stop and start with a claim (2026-12-30).** `usb_acm_cli_stop()` parks the
reader but keeps a claim; `usb_acm_cli_start()` now starts the reader again
when a claim exists, also with `gps` and `console` both off (before, the
owner got no bytes until the next attach). Not host-testable (FreeRTOS
glue).

## Files

`usb_acm_cli.c` (the host glue, the port, the RX task),
`usb_acm_cli_console.c` (the console's request/response and the `acm` bridge
endpoint, moved out of `usb_acm_cli.c` 2026-12-17),
`usb_acm_cli_claim.c` (the serial claim), `usb_acm_claim_core.c` (its
pure gap and drop measures),
`usb_acm_cli_cdc.c` (the CDC-ACM class callbacks, moved out of `usb_acm_cli.c` 2026-12-15), `usb_acm_cli_events.c` (the `usb_gps` and `gps_fix` status providers), `usb_acm_cli_cp210x.c` (the CP210x back-end), `usb_acm_port.c` (the pure
per-chip rules), `usb_acm_cli_poll.c`
(the fix cache and the dongle poll task), `usb_acm_cli_settings.c` (the field
table, on_apply), `usb_acm_cli_migrate.c` (the pure v1 -> v2 migration),
`usb_acm_cli_http.c`, `usb_acm_cli_cli.c`, `usb_acm_gps.c` (the dongle's JSON
parser), `usb_acm_nmea.c` (the NMEA reader), `usb_acm_gps_order.c` (the
pure `gps_sources` parse).

## Memory footprint (estimated)

Internal: the two 64 B DMA buffers (heap, while either switch is on or
once a claim was made), the claim's mutex (80 B .bss), the
StreamBuffer control block, the task TCBs and mutexes. PSRAM: the 2 KB
StreamBuffer store, the 4 KB RX task stack, the 4 KB poll task stack, and
(2026-12-09) the two 12 B port slots. The CP210x back-end adds no buffer of
its own; the CherryUSB driver it enables holds one 64 B internal control
buffer and one class struct. Flash writes: none (settings are the manager's).

The order of the GPS sources (2026-12-02), measured 2026-12-11 in the
linker map of the WiCAN PRO image: 24 B internal `.data` (the default
order and its count, in place before the settings apply: 16 B; their
spinlock: 8 B) and 12 B of PSRAM `.bss` (the three getters). No task, no
heap.

## Testing

Host suite (`host_test/`, 24 tests; 2026-12-30 +1, `test_claim_ids_after_swap`; the usb events are glue over `event_manager_status_changed()`, a hint, tested in event_manager): the pure `usb_acm_gps_parse`, the
`gps -p -j` → fix mapping incl. the `"lat"` vs `"cached_lat"` quote
disambiguation and the "valid:false → not a fix, cached position not
adopted" rule; the NMEA reader (2026-10-07): GGA then RMC = a fix with
the merged satellites, altitude and HDOP accuracy, an RMC alone and a GN
talker, a lost fix (status V) and the sentences that only count (GSV, VTG,
a GGA without a fix), a flipped byte rejected by the checksum, bytes fed
seven at a time across sentence boundaries, an over-long line dropped
whole; and the migration (2026-10-11): a stored `enabled` true and false
carried into `console`, a document without the key, a v2 document left
alone, bad input refused; and the `gps_sources` parse (2026-12-02): the
default, the car first with spaces around the words, a source left out,
one alone, an empty list, and the refusals with their sentence (an unknown
word, a word twice, an empty item, a trailing comma, capitals, a space for
a comma); and the walk over the order (2026-12-11): a live USB fix served
before the car's without the car being asked, the car's with the car
first, a source left out never asked, a source without a live fix or with
nothing to say passed over, an empty list asking nobody; and the port rules (2026-12-09): the chip words, only the
ESP32 serial-JTAG on CDC-ACM is skipped, and the dongle's poll goes only to
an Espressif CDC-ACM device (never a CP210x, another vendor's radio, a GNSS
receiver or a device without ids); and the serial claim's measures
(2026-12-18): a gap at exactly idle_ms and not before, the quiet
marker once per quiet period, no marking at idle_ms 0, the clamp, drops
summed and saturating, the poll interval; and a fuzz of 20,000 chunks a
seed over 8 seeds, cut at random sizes with random spacing and random
takes, in which every byte is taken or told dropped once and a chunk is
marked a gap exactly when idle_ms of quiet came before it; a vid:pid
claim against the bound device, another one and one gone. The suite needs cJSON (`main/idf_component.yml`;
the bench Pi is offline from the registry: copy another suite's
`managed_components` + `dependencies.lock` next to `host_test/`).

The rest of the component is inseparable from live USB host I/O + DMA (no
pure unit on the `linux` target); it is covered on the bench:
`tools/testbench/usb/usb_gps_bench.py` (`USB GPS PASS`: the receiver read
from boot with the console off, the fix when the sky allows, `gps_*` in
autopid, the Home Assistant push's `gps` block, the switch off = ignored)
and the espnetlink dongle's console (`ESPNETLINK TARGET PASS`,
`tools/testbench/usb/espnetlink_bench.py`, needs `console` on): the
RX-settle collector, the HTTP/bridge paths, and the GPS poll → autopid
publish path run on real hardware.

## Status providers `usb_gps` and `gps_fix` (2026-12-15)

`usb_gps` ("USB GPS receiver connected") is true while a device is bound and
streams NMEA; `gps_fix` ("GPS position available") is true while any GPS source
has a live fix, in the order of the `gps_sources` setting (what `GET /api/gps`
serves; a cache read). Values `${status.usb_gps}` / `${status.gps_fix}`, event
`status.changed {id, ready}` (event_manager README). Hints: attach, detach, the
first NMEA sentence, and the fix cache's one writer; the call leaves a hint only,
the dispatcher's pass reads both providers and announces the edge (event_manager
README), so a fix of the link or the car that comes or goes, or one that ages
out, is announced by the next pass too. `usb_acm_cli.c` was at 700 lines: the two
CDC-ACM class callbacks moved to `usb_acm_cli_cdc.c`, which paid for the three
one-line calls. New requirement: `event_manager`.

**Link anchor (2026-12-15).** `usb_acm_cli_cdc.c` holds only the strong
`usbh_cdc_acm_run/stop`, which override CherryUSB's WEAK no-ops. In a static
archive the linker pulls an object only for a symbol that is still missing, and the
weak definition already satisfies it, so with nothing referring to the file the
overrides were never linked and no CDC-ACM device bound. `usb_acm_cli_init()` now
calls the empty `usb_acm_cli_cdc_link()` in that file; the object is then needed
and its strong symbols win. (`WHOLE_ARCHIVE` on the component would do the same
for every object; one anchor is the smaller change.) `usb_acm_cli_cp210x.c` is
referred to by `usb_acm_cli.c` (the bulk in/out calls), so it was never at risk.
The check on a build is `nm` on the ELF: `usbh_cdc_acm_run` must come from
`usb_acm_cli_cdc.c.obj`.
