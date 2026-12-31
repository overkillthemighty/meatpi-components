> **App developers (Android/iOS/desktop): the on-air contract lives in**
> **[`BLE_API.md`](BLE_API.md)**, advertising, pairing, every service/
> characteristic UUID with byte-exact values, pipe semantics, and the
> WiFi-handover behavior an app must expect (2026-07-05). The HTTP API
> and J2534 ride on stream channels: `ble_http/BLE_HTTP_PROTOCOL.md`,
> `j2534_server/J2534_WIRE_PROTOCOL.md` (2026-09-21).

## The pairing window (settings v7, 2026-12-05)

The second half of item A7 (EN 18031). A fixed passkey can be found by
trying, and the pairing guard below only slows that down. So a NEW phone is
heard only while pairing is open, and pairing opens only when something the
owner did says that a phone of theirs is about to pair. A phone that is
paired never goes through the window: it connects and encrypts with its
bond at any time.

| Key | Type | Default | Meaning |
|---|---|---|---|
| `pairing_window_min` | int 0 to 60 | 5 | the minutes an opening lasts. 0 = no window: pairing is open from every start, with no end, as it was before this setting. With `bonding` off there is no window either, whatever this says (no pairing is kept, so every connection pairs anew) |
| `pairing_at_boot` | bool | true | the device opens pairing by itself at the starts named below (the page: "Open pairing by itself"). Off: pairing opens only when the owner asks |

**What opens pairing**, each time for `pairing_window_min` minutes:

1. the first start with Bluetooth on after it was off;
2. the first start with a new passkey (the start that forgets the stored
   pairings, see below);
3. `POST /api/ble/pairing` with `{"open":true}`: "Pair a new device" on the
   page;
4. `ble_manager_pairing_open()` from the firmware: in the WiCAN firmware a
   short press of the device's button.

1 and 2 need `pairing_at_boot`. A plain start (a restart, a wake, a power
cycle) opens nothing: somebody who can only cut the unit's supply does not
get a window.

**What closes it**: its time (an `esp_timer` one-shot); the first pairing
that succeeds (**one phone an opening**: a second phone needs a second
opening); `{"open":false}` ("Close pairing"); a restart (an opening is
stored nowhere).

**While pairing is closed:**

- a pairing that reaches the passkey step is turned away right there: the
  link is ended with `BLE_ERR_AUTH_FAIL` in `BLE_GAP_EVENT_PASSKEY_ACTION`
  and the passkey is never put into play. Nothing about the passkey can be
  learned from such a try, so the pairing guard counts nothing;
- a peer that asks to pair again over a bond the unit holds is ignored
  (`BLE_GAP_REPEAT_PAIRING_IGNORE`): the stored bond stays. A phone that
  lost its bond pairs again after the next opening;
- the Security Request at the connect (`security_request`) goes only to a
  central the unit holds a bond for (`peer_is_paired()`:
  `ble_store_read_our_sec()` on the peer's identity address), so a strange
  phone is not asked for a passkey that would be refused;
- each refusal is filed in the security log (`ble_pair_failed`, detail
  `pairing is closed`) and logged in a paced W line.

**The note behind "the first start with Bluetooth on".** One byte in NVS
(namespace `blm_bonds`, key `was_on`), written only when it changes: 1 at a
start with Bluetooth on, 0 at a start with Bluetooth off that follows one
with it on. A unit that never had Bluetooth on writes nothing. **A unit
that comes from a firmware without the note opens one window at its first
start with this firmware** (no note reads as "was off"): the owner of a
unit that runs Bluetooth gets five minutes after the update, and pairing is
closed from the next start on. Phones that are paired notice nothing.

**No window** (`pairing_window_min` 0, or `bonding` off): with
`pairing_at_boot` on pairing is open from every start with no end, the
behaviour of every firmware before this one; with it off pairing is closed
until the owner opens it, and then stays open until it is closed or the
unit restarts. A pairing does not close an opening without an end.

**What the owner sees.** `GET /api/ble` carries `pairing_enabled` (open
now), `pairing_left_s` (the seconds an opening with an end still has, else
0) and `pairing_window_s` (the window in force, 0 = none, also while
Bluetooth is off). The page's Bluetooth card shows a pairing row with the
state, a countdown and the button. The log says at every start which of the
three it is ("pairing is open for 300 s (Bluetooth was switched on)",
"pairing is open, with no end (no pairing window)", "pairing is closed: a
paired phone connects as before, ...") and each change after it. The
security log gets `ble_pairing` for every opening (detail: `5 min` or `no
end` for the owner's, the reason for the device's own). A listener
(`ble_manager_set_pairing_cb()`, one, called with true when an opening with
an end begins and false when it is over) lets the firmware show it: the
WiCAN firmware breathes its LED blue for that time.

`POST /api/ble/pairing` answers `{"ok":true,"pairing_enabled":..,
"pairing_left_s":..}`, 400 for a body without `open` as true or false, and
409 (`{"error":"Bluetooth is off"}`) while Bluetooth is off or its stack is
not up. Asking again while pairing is open starts the time anew.

**What this does not do.**

- It does not replace the passkey: inside an opening the passkey rule and
  the pairing guard are all that stands between a stranger in radio range
  and a pairing. The window makes those minutes few and chosen by the
  owner.
- A refusal at the closed window is filed like a failed pairing, in the
  security log's access class, where a repeat within a minute raises a count
  in flash. A phone that lost its bond and keeps trying can add up writes
  that way (the log's own `flash_churn` watch counts them).
- The Bluedroid backend (not built) does not know the window: its handlers
  ask `blm_core_pairing_allowed()`, which is the window's state, and
  nothing more.
- No console command opens pairing (the command table is nearly full, and
  the console is the owner's already).

Files: the window's rule is pure and host-tested (`blm_pw_*` in
`ble_manager_pairguard.c`, six tests in `host_test/main/test_pairguard.c`);
its run-time state, the timer, the log lines and the security log records
are in `ble_manager_pairing.c`; the note in `ble_manager_bonds.c`; the
hooks in `ble_manager_gatt_nimble.c`; the route in `ble_manager_http.c`.
On a unit: `tools/testbench/ble/ble_pairing_window_legs.py` in the WiCAN
firmware (stage `blesec`).

## A passkey of the owner's and the pairing guard (2026-12-04)

Item A7 of the EU cybersecurity list (EN 18031): every unit left the
factory with the same passkey, 123456, and a pairing could be tried as
often as somebody liked. Two rules since, and one credential for the HTTP
API over Bluetooth (`ble_http/README.md`, "Who a request is").

**The passkey rule.** Bluetooth is not switched on, and no setting of it is
saved while it is on, with the factory passkey:
`blm_ident_passkey_check(enabled, passkey)` (pure) refuses `enabled` with
123456 in `on_validate`, and a PUT answers 400 with its words ("Bluetooth
needs a passkey of your own: 123456 is the factory passkey, choose another
6-digit number"). The web page offers a random one (100000 to 999999).
The settings shape did not change (no new version): the default passkey
is still 123456, which a unit with Bluetooth off holds and never uses.

- The rule is not applied at the boot pass of the settings (`s_configured`,
  the way `wifi_manager` treats its factory AP password): the stored object
  is validated at boot, and a refusal there would put the whole object back
  to its defaults. **A unit that ran Bluetooth with 123456 before the update
  therefore keeps running with it**, logs one W line at every boot
  ("Bluetooth runs with the factory passkey: choose your own..."), says
  `passkey_factory: true` on `GET /api/ble`, the page shows the note, and
  its next save of the Bluetooth settings needs a passkey of its owner's.
  Its requests on the HTTP API channel do not count as the owner's while
  the passkey is the factory one.
- `ble_manager_passkey_is_factory()` (public) is what `ble_http` asks.

**A new passkey ends the stored pairings.** A pairing proves that its
phone knew the passkey of that day, and a bond outlives it: without this
rule a phone that was paired while the passkey was 123456 stayed a paired
phone after the owner had chosen a passkey, and its requests on the HTTP
API channel would have counted as the owner's. The unit keeps a tag of the
passkey its bonds belong to (one u32 in NVS, namespace `blm_bonds`, key
`key_tag`; `blm_bond_key_tag()`, one tag per passkey) and compares it at
the stack bring-up (`blm_bonds_boot()`). When the passkey of a boot is
another one, the backend forgets every bond once its store is loaded, in
`on_sync` before the first advertisement: the keys of both sides, the
stored subscriptions and the address records of every peer, not the
unit's own identity key. One W line says how many went. Then the new tag
is written; a power cut in between finds the old tag again and nothing
left to forget.

- Every phone pairs again with the new passkey. A phone that still holds
  its old bond has to forget the device first: its key no longer fits, as
  after a factory reset of the unit (`BLE_API.md` 2, "Bond loss
  recovery"). Its failed reconnects are no pairings with the passkey in
  play, so the pairing guard does not count them.
- **A unit that holds no tag yet keeps its bonds** (`blm_bonds_stale()`:
  the first start with this firmware writes the tag of the passkey it
  finds). So the update unpairs nobody. The price: on a unit whose owner
  had changed the passkey before the update, a bond made earlier under
  123456 is not known as one and stays. The strict rule (forget once at
  the update whenever the passkey is not the factory one) is one line, and
  would make every owner pair again once.
- A tag that cannot be read keeps the bonds and writes nothing; a tag that
  cannot be written is tried again at the next start (the bonds of that
  boot are then forgotten once more). Both say so in a W line.
- NimBLE backend only; the Bluedroid backend, which is not built, does not
  call it.

**The pairing guard.** The passkey is a fixed number, and with passkey
entry of LE Secure Connections the two sides commit to it one bit per
round. A stranger who guesses a bit wrong ends the pairing with a failure
and knows that bit from then on: a 6-digit passkey (20 bits) is found with
20 failed pairings at most, 10 on average. A failed pairing is therefore
worth far more than a wrong password, and the wait behind it is steep:

| Failed pairings in a row | 1, 2 | 3 | 4 | 5 | 6 | 7 | 8 | 9 and more |
|---|---|---|---|---|---|---|---|---|
| Wait before the next pairing is heard | none | 60 s | 4 min | 16 min | 64 min | 4.3 h | 17.1 h | 24 h |

(`BLM_PG_FREE` 2, `BLM_PG_BASE_S` 60, `BLM_PG_FACTOR` 4, `BLM_PG_CAP_S`
86400.) Ten failures take more than 46 hours and twenty more than 11 days;
before, nothing but the seconds a pairing takes stood between two tries.

- **What a failure is**: a pairing in which the passkey was put into play
  (`BLE_GAP_EVENT_PASSKEY_ACTION`, the inject) that did not end in a secured
  link, whatever ended it: a wrong passkey, a peer that gave up, the 30 s
  timeout, the link dropped. A phone that reconnects with its bond does not
  pair, so it is never counted and **never kept out**.
- **While the unit waits**: it sends no security request at the connect, a
  pairing that reaches the passkey step is turned away (the link is ended
  with `BLE_ERR_AUTH_FAIL` right there: NimBLE ignores the return value of
  the passkey event, so a refusal without the disconnect would run into the
  30 s timeout with the passkey never in play), and a peer that asks to
  pair again over a bond it holds is ignored
  (`BLE_GAP_REPEAT_PAIRING_IGNORE`: the stored bond is kept).
- **What ends the row**: a pairing that succeeds, a new passkey, the
  owner's `POST /api/ble/pairing/reset` ("Allow pairing now" on the page),
  7 days without a failure (`BLM_PG_FORGET_S`), or the unit losing its
  supply.
- **The count outlives a restart and a sleep**: the record (`magic`,
  `fails`, a tag of the passkey it belongs to, a check word) is in RTC
  memory (`RTC_NOINIT_ATTR`), random after a power-on and then taken as
  empty. A restart never shortens a wait: the wait the kept count stands
  for starts again in full with every boot. The tag is a fold of the
  passkey, not the passkey.
- `GET /api/ble` carries `passkey_factory`, `pair_failed` and
  `pair_wait_s`; the log has a W line for a failure, for a kept count at
  boot and, paced (the 1st to 5th, then every power of two), for a pairing
  turned away. No line carries the passkey.

Files: `ble_manager_pairguard.c` (pure: the rule, the wait, the record,
the tag of a passkey; `host_test/main/test_pairguard.c`, 8 tests),
`ble_manager_pairing.c` (the record in RTC memory, a spinlock, the log
lines), `ble_manager_bonds.c` (the tag in NVS through `flash_jobs_run()`,
its log lines), the hooks in `ble_manager_host_nimble.c` (the bonds at the
host's sync) and `ble_manager_gatt_nimble.c` (connect, disconnect,
encryption change, the passkey event, repeat pairing) and
`ble_manager_gatt.c` (the Bluedroid backend, which is
not built: the guard's two calls only), the route in
`ble_manager_http.c`.

**What this does not do.**

- A fixed passkey stays the weak part: the guard slows the search, it does
  not end it. The pairing window (the section above, 2026-12-05) is the
  second half: a new pairing is heard only for the minutes the owner opened
  it for. The lab's question on passkey entry stays open.
- The wait counts the running time of one boot. A unit that sleeps most of
  the day may not reach the end of a long wait by itself: the owner lifts
  it on the page, or unplugs the unit once.
- Eight failed pairings by a stranger in radio range keep a NEW phone from
  pairing for a day (the owner's paired phones go on working, and the
  owner can lift the wait). That is the price of the steep wait.
- `BLE_GAP_EVENT_REPEAT_PAIRING` outside a wait still deletes the stored
  bond of an address before the new pairing has succeeded (the handler as
  it was, "the phone re-pairs, the device drops its stale entry"): a
  stranger who uses a bonded phone's address can make the unit drop that
  bond, and the owner's phone then has to pair again. Read from the code,
  not reproduced; not changed here. Since 2026-12-05 this is left only
  while pairing is open: with pairing closed the request is ignored and the
  bond stays.

### What goes to the security log (2026-12-04)

`ble_paired` for a pairing that succeeded, `ble_pair_failed` for one that
did not (detail `did not succeed`, `ended with the link` when the link went
away during it, `turned away` when the pairing guard refused the try,
`pairing is closed` when the pairing window was closed, 2026-12-05),
`ble_passkey` when the settings bring a passkey that is a new one (detail:
`N pairing(s) forgotten`), and `ble_pairing` when pairing is opened (the
section "The pairing window"). No address of a phone is in these records: a
phone's address is random and changes. On a unit: the stages `blesec` and
`seclog` of the WiCAN firmware, with the bench Pi's adapter as the phone.

## The advertised address and the pairing request (settings v6, 2026-11-02)

Three field reports of 2026-11-02 (a Home Assistant user whose presence
automation lost the device, a Discord thread about apps that worked on 4.x
and got nothing on 6.0) came down to three differences from firmware 4.5x,
all undone on Ali's word ("behave like 4.5x unless there is a major security
concern"):

| Key | Type | Default | Meaning |
|---|---|---|---|
| `address` | enum public / private | `public` | `public` = the fixed hardware address (the station MAC + 2), what 4.x advertised (Bluedroid kept `BLE_ADDR_TYPE_PUBLIC`; its `config_local_privacy` call only resolved the peers' addresses): presence detection by MAC and apps that remember the address work. `private` = the controller's resolvable private address from our IRK, a new one at every advertising restart (so after every disconnect) and every `CONFIG_BT_NIMBLE_RPA_TIMEOUT` (15 min): the v6 betas before this. A bond holds the public identity either way, so the switch keeps paired phones |
| `security_request` | bool | `true` | the device sends an LL Security Request one second after the connect, if the link is still plain by then and either pairing is open or the central is a paired one (2026-12-05), as 4.x did (`esp_ble_set_encryption` on connect): the phone pairs now, or encrypts with its bond, and the app's first write lands on a secured link. Off for a Windows app with its own pairing ceremony (WinRT custom pairing cannot join a peripheral-started system pairing, the 2026-09-21 finding that had removed the request; `ble_phy_pc.py` turns it off for its leg). The second matters: a central that pairs or encrypts on its own at the connect (a bonded Android, the simulator's bench central) is secured first and gets no request at all; sent from the connect event itself, or a quarter second in, the request went out while a bonded NimBLE central's LL encryption was still in flight (no SMP procedure on our side to answer `EALREADY`), the central answered it with a second encryption, and that restarted its discovery (the blethru 2M leg, 2026-11-02, twice) |

The third difference is not a setting: the subscribe (a CCCD write on FFF1,
FFF3, FFF5) needs the paired link again, as the 4.x table had it
(`ESP_GATT_PERM_WRITE_ENC_MITM` on the CCCD). NimBLE gates a CCCD only
through the `BLE_GATT_CHR_F_NOTIFY_INDICATE_ENC/AUTHEN` flags of its
characteristic, which the table did not set, so a plain link subscribed
FFF1 silently and its write-without-response to FFF2 was dropped before
the access callback (no error, no log line): an app that only subscribes
and writes never paired. With the flags the subscribe is answered
Insufficient Authentication and the phone pairs right there. Measured
before the change with `tools/testbench/ble/ble_addr_probe_pi.py`
(`testing/ble_addr_probe.md`); `GET /api/ble` carries `address`,
`address_type` and `security_request`. The factory bridge for the data
pipe (`br_ble_obd`, bridge_manager v2) is the fourth piece: on 4.x
Bluetooth on WAS the ELM pipe to the chip.

## A bonded phone's reconnect: the encryption can land before the connect (2026-11-08)

With this NimBLE (IDF 6.1) the peripheral's CONNECT event is not reported at
the connection-complete event: `ble_gap_rx_conn_complete()` only starts a
Read Remote Version exchange and `ble_gap_event_connect_call()` reports the
connect when that completes, about three connection intervals later. A
bonded iPhone starts encryption within one interval, so its ENC_CHANGE
reaches the GATT backend BEFORE its CONNECT. The backend's `s_secured` flag
followed ENC_CHANGE and the CONNECT handler cleared it: on the iPad's
reconnect of 2026-11-08 14:11 the console read `pairing success` 92 ms
before `client connected`, the subscribe went through on what the flag
called a plain link (NimBLE's ATT server gates the CCCD on the real state,
which was encrypted), the app's first writes were refused as unpaired
(`data write rejected: link not securely paired`), the one-second security
request went out on an encrypted link and iOS paired again (a second PIN
prompt), and Car Scanner reported "connection failed" after 12 s. The RealDash
report of 2026-11-07 ("four to five attempts at every app start" on an iPhone)
is this.

Since the fix: the CONNECT handler reads the link's live security state
(`ble_gap_conn_find`, `sec_state.encrypted && authenticated`) instead of
assuming a plain link, logs `link already encrypted with the bond at the
connect` and raises the channels' SECURED event when it is; the security
request timer checks the live state as well; `blm_gatt_secured()` re-syncs
the flag from the live state whenever it reads false on a connected link.
Proven on the iPad the same afternoon: the reconnect at 14:22 logged the
same order, then the new line, the subscribe at +0.3 s, the first write at
+0.9 s, no rejection, no pairing request, no PIN.

## The data pipe under overload (2026-11-18)

A phone's link carries some 15 to 20 KB a second on the bench; a CAN bus
makes more than that as soon as it is busy. A connection row that puts a
bus on the pipe (`can` to `ble` with slcan, RealDash, GVRET or the raw
records) therefore runs with the pipe overloaded as a matter of course.
Three things went wrong there. Two were found by reading, the third by the
bench that was written to show them
(`tools/testbench/ble/ble_overload_bench.py`, stage `bleoverload`,
`testing/bleoverload.md`), with a bus at 2,000 frames a second as slcan
text:

1. **A unit was cut.** The bridge hands the pipe whole units (whole slcan
   lines, whole records), up to 1 KB at a time. `blm_io_queue_tx` split a
   unit into 128-byte chunks and stopped at the first chunk that found the
   queue full, so its head went to the central and its tail did not. The
   central read half a line glued to the next one: 19 such pieces among
   13,525 lines.
2. **Nothing counted what was lost** where a bench or a user could read
   it: 538 KB in 19 s, on no route. A packet the link did not take inside
   the 100 ms notify wait was dropped with no count at all.
3. **The central's writes stopped arriving, and it dropped the link.** A
   notification the link has not taken yet stays in the host, in the host's
   own buffers (msys), and an empty pool was the only brake on the task
   that notifies. msys is two pools; a notification built with
   `ble_hs_mbuf_from_flat` takes every block from the small one (32
   blocks), so ten waiting notifications emptied it. The host takes the
   buffer for the answer to a write from that same pool, BEFORE it carries
   the write out. A write that arrived then was neither carried out nor
   answered (`NimBLE: ble_att_svr_pkt rc=6` on the console), and the
   central ended the link when its ATT timeout ran out, 30 s later. Seen in
   every run: of the writes sent during the flood, the first few were
   answered, then one was not.

What the pipe does now:

- **A unit goes into the tx queue whole or not at all**
  (`blm_io_queue_tx` asks for the room first, `blm_pack_chunks`). The queue
  is 128 chunks, 16 KB in external RAM (it was 32). A unit that does not fit
  is dropped and counted: `pipe.tx_drops` (units) and `pipe.tx_drop_bytes`.
  The warning for it (`tx queue full`) is written once a second at most.
- **Once a unit is in the queue it reaches the central** while the link
  lives. A packet the link does not take inside the notify wait is kept and
  offered again (`pipe.tx_holds` counts the waits); only a packet the stack
  refuses for a reason that waiting does not cure is dropped
  (`pipe.notify_drops`, `pipe.notify_drop_bytes`). So the stream a central
  reads never has a piece missing from its middle: what is lost is lost in
  whole units, at the queue's door.
- **A notification's bytes ride in a pool of our own**
  (`ble_manager_gatt_tx.c`, `BLM_NOTIFY_POOL_BLOCKS`, 8 blocks of 554 bytes
  in external RAM), not in the host's buffers. At most 8 notifications
  wait in the host at a time, whatever their size; each still takes one
  small host buffer for its header, which leaves the host 24 of its 32. A
  try that finds the pool empty backs off as it did for an empty msys;
  `pipe.buffer_waits` counts those tries. What waits in the host also
  waits in front of every answer, so the pool is small: the pipe's own
  queue is where a backlog belongs. This holds for every notification of
  this component (the data pipe, the CLI, the stream channels).
- **When the link ends, what was queued for it is dropped at once**, so the
  next central starts on an empty pipe (the old loop took a chunk every
  100 ms).
- **The stack's log tag is at WARN** (`NimBLE`, registered in
  `ble_manager_init`). At INFO it printed two lines for every
  notification, some 130 lines a second during a stream. That filled the
  log ring in seconds: the one line that explained fault 3 was gone from
  the ring a minute later and only a console capture still had it.
  `PUT /api/logs/level` with the tag brings the lines back.

The counts are since boot, on `GET /api/ble`, object `pipe`:
`tx_drops`, `tx_drop_bytes`, `tx_holds`, `notify_drops`,
`notify_drop_bytes`, `buffer_waits`.

The same bench with the changes: `BLE OVERLOAD PASS`, 13 checks (2026-11-18 15:32, image `c905eda7...`). Of 24,242 frames 10,256 lines arrived (18.1 KB a second), none cut; 307,692 bytes did not arrive and 307,692 are counted; 11 of 11 writes sent during the flood were answered (the slowest 0.62 s) and reached the bus; the link stayed up.

Not changed, tried and not shown: a write to FFF2 that the bridge behind
it has no room for is taken in part and acknowledged (`blm_core_on_rx`
queues what fits and counts the rest, `drops sub` in the session summary).
The bench kept the bus full so that the unit could not send, and wrote 240
times 35 lines with response: the unit took every write, handed every line
to its CAN interface, and that interface gave up on what it could not send
(`tx_lost` on `/api/can`). The bridge's queue never filled. A bus with no
node that acknowledges, at a low bit rate, would be the place to look.

Pure logic and its test: `blm_pack_chunks` in `ble_manager_pack.c`,
`test_chunks_a_unit_needs` in `host_test/main/test_pack.c`.

## Session log lines (2026-11-08)

A field report about an app ("RealDash takes four tries", "Car Scanner
pairs and shows nothing", "drops after a minute") used to leave two
console lines, `client connected` and `client disconnected`, and the build
compiles the debug level out (`CONFIG_LOG_MAXIMUM_LEVEL` 3), so nothing
said who connected, which connection window the phone settled on, when it
paired, when the app first wrote, how much flowed, or why the link ended.
Those facts are what separate an app problem from a link problem from a
pipe problem, so every session logs them at INFO, one line per milestone
(a handful per session, standard section 10), all under the `ble_manager`
tag:

| Line | When | What it says |
|---|---|---|
| `client connected: peer 5A:.. (random), interval 30.00 ms latency 0 timeout 720 ms; asking 20-40 ms` | the connect | the central's on-air address and type (a phone shows a random one), the window it opened with, the window this device requests (`conn_profile`) |
| `connection update: interval 15.00 ms latency 0 timeout 4000 ms (120 ms after the connect)` | every accepted parameter update | what the central settled on: a 30 ms or 45 ms interval is an iPhone's default, 7.5 or 15 ms a fast Android; each ELM exchange costs two to four intervals |
| `security request sent (the link was still plain)` | one second after the connect, if nothing secured it first | the `security_request` setting at work; a bonded Android encrypts before it and the line is absent |
| `pairing success (bonded 1)` or `pairing failed (status 0x...)` | the encryption change | as before, plus whether the keys were kept |
| `data pipe subscribed (notify, by the central, 1900 ms after the connect)` | the FFF1 CCCD write | the ELM apps' first step; `restored from the bond` when the stack replayed a bonded phone's subscription; `link still plain` names a subscribe that slipped through unpaired |
| `first app write 2310 ms after the connect (secured, 4 B)` | the first FFF2 write of the session | when the app started talking; `plain` would mean a write on an unsecured link (the GATT flags refuse it, so it should never read so), `no bridge on the pipe` names a device without a `ble` connection row |
| `client disconnected: the peer ended it (0x213); 83.2 s, secured 1.8 s, first write 2.3 s, last write 0.4 s before end, pipe subscribed, app->dev 412 wr 3214 B, dev->app 1380 ntf 25160 B, drops sub 0 tx 0` | the disconnect | the reason in the Core spec's words with NimBLE's code (0x200 + the HCI code: 0x213 the phone closed it, 0x208 the radio link was lost, 0x216 this device closed it, 0x23E the connection never came up, 0x206 the phone holds a stale bond, 0x205 the pairing failed), then the whole session in numbers: its length, when it was secured, the app's first and last write, whether the pipe was subscribed, the writes and bytes app to device (`wr`), the notifications and bytes device to app (`ntf`), the drops of the subscriber queue (`sub`, bridge side) and of the radio queue (`tx`). Short words on purpose: the log manager's line is 256 bytes and a longer line is cut without its newline |

Reading them: a session that is `never secured` with `no app write` is a
central that connected, was asked to pair and left (a stale bond on the
phone, a refused passkey, or an app that scans and probes every device;
the bench Pi's stale bond on 2026-11-08 read `pairing failed (status
0x007)` then `authentication failure (0x205); 1.0 s, never secured, no app
write`, sixteen times in a row, until the bond was removed); a secured
session with writes and `0 ntf` is a pipe with nobody on the other end
(the Connections page, or the OBD chip down); a big `last write ... before
end` with a supervision timeout is a phone that walked away; writes
without a `data pipe subscribed` line is an app that never asked for
notifications. The words come from
`ble_manager_diag.c` (pure, `host_test/main/test_diag.c`), the live
session sits in `ble_manager.c`, the GATT layer feeds it from its events
(`blm_core_on_connect` with the link's `blm_link_info_t`,
`blm_core_on_conn_update`, `blm_core_on_secured`,
`blm_core_on_data_subscribe`, `blm_core_on_tx` from the IO task's
notifications, `blm_core_on_disconnect` with the reason). The Bluedroid
backend passes no link and no reason and keeps the two plain lines. The
bench side that reads them beside the counters is
`tools/testbench/ble/app_session_capture.py` (`testing/app_session_capture.md`).

## Bluetooth memory profile (settings v5, 2026-10-31)

Bluetooth on this build costs about 38 KB of internal RAM (the bench unit:
49.5 KB free with it off, 11.3 KB with it on, station on the Lean WiFi
profile with the ESPNetLink dongle enumerated; the boot line says `WICAN
RAMMAP ble_manager=39860`), which left a default-mode device with Bluetooth
one burst from failed saves and no room for Tailscale (issue 1024). The
ESP32-S3 controller sizes itself from `esp_bt_controller_config_t` at
`esp_bt_controller_init()`, RUNTIME fields read once, so the sizing is a
setting applied at the next boot, the `wifi_ram_profile` model:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `ble_ram_profile` | enum full / lean / custom | `lean` | `full` = the build's Kconfig sizing (today's behaviour and the BLE 5 options); `lean` = one phone at a time, legacy advertising on the 1M PHY, no scanning (an add-on's scan is refused, 2026-12-28): `ble_max_act` 2, the 12 static ACL TX buffers kept, the scan feature and its duplicate caches off; `custom` = the three knobs below |
| `ble_max_act` | int 2..10 | 4 | custom only: controller activities = connections plus advertising instances, 828 B each (Kconfig `BT_CTRL_BLE_MAX_ACT`) |
| `ble_acl_tx_bufs` | int 0..12 | 12 | custom only: static ACL TX buffers, about 270 B each; fewer than 12 brings back the silent notification loss of 2026-09-22 when the heap is low |
| `ble_scan_cache` | int 0 or 10..1000 | 100 | custom only: the scan duplicate cache; 0 = the scan feature and both caches off (no scan possible, see "The scan arbiter"); 1..9 refused by `on_validate` |

Rules: under `lean` the `advertising` and `phy` words must be `legacy` and
`1m` (`on_validate` refuses the others with a reason the UI and the API
show; `on_apply` forces them for a stored object from before the rule).
Migration v4 to v5 (`on_migrate`): a device that had chosen a BLE 5 option
(`advertising` extended or both, `phy` other than 1m) gets `full`, every
other device takes the default. The controller's BLE 5 feature set is NOT a
knob: the NimBLE host is compiled with it (`CONFIG_BT_NIMBLE_50_FEATURE_
SUPPORT`) and `esp_bt.h` ties `ble_50_feat_supp` to the host's choice; the
measurement build's `ble_5_features=false` row took the device off the bench
network within a minute of its boot (no crash recorded), and the knob went
before the final image.

Mechanics: `blm_ident_ram_config()` (pure, `ble_manager_pack.c`, host-tested
in `host_test/main/test_ram.c`) maps the profile onto `blm_ram_cfg_t`;
`blm_ctrl_configure()` (`ble_manager_ctrl.c`) writes it into the
`BT_CONTROLLER_INIT_CONFIG_DEFAULT()` struct either GATT backend builds, logs
`ble ram profile=<word> (act=.. acl_tx=.. scan=.. ble5=..)` once per
bring-up and keeps the applied sizing for `GET /api/ble` (`ram_profile`,
`ram`). The NimBLE backend makes the port's three calls itself
(`esp_bt_controller_init`, `esp_bt_controller_enable`, `esp_nimble_init`)
because `nimble_port_init()` builds the default config internally and
refuses a controller that is already up; `nimble_port_deinit()` still undoes
all three. Each bring-up also logs `internal RAM per step: controller init
N, enable N, host init N, services N, host task N B`.

**Measured (2026-10-31, bench unit 68ee8f5a653d, station on the Lean WiFi
profile, the dongle enumerated; `ble_ram_bench.py --measure`, the free
internal heap at 75 s of uptime, `.\test.ps1 bleram` for the gate rows):**

| row | internal free | min free | against Full |
|---|---|---|---|
| Bluetooth off | 49.5 KB | 38.8 KB | - |
| Full (act 4, ACL 12, scan cache 100) | 11.3 KB | 5.7 KB | Bluetooth costs 38.1 KB |
| act 2 | 13.2 KB | 7.6 KB | +1.9 KB |
| ACL buffers 6 | 12.9 KB | 7.3 KB | +1.6 KB |
| ACL buffers 0 | 14.4 KB | 8.8 KB | +3.1 KB |
| scanning off | 12.6 KB | 7.0 KB | +1.3 KB |
| **Lean** (act 2, ACL 12, scanning off; the gate run on the final image, where Full read 11.4 KB) | 14.5 KB | 9.0 KB | +3.2 KB (Bluetooth costs 34.9 KB) |

Where the 38 KB goes (the per-step line of a Full bring-up, 84.5 KB free
before it): `esp_bt_controller_init` 34.3 KB (the activities 3.3, the ACL
buffers 3.2, the scan caches 1.3, the controller task's 3.5 KB stack, and
about 22 KB of the controller library's own state that no config field
reaches), `esp_bt_controller_enable` 0, `esp_nimble_init` 1.0 KB, the GATT
services 16 B, the NimBLE host task 4.4 KB (its 4 KB stack is internal by
IDF's design: the NVS bond store writes from it, and a flash write from a
PSRAM stack is forbidden, standard §2). So the profile moves what the config
can move: about 3 KB on Lean, 8 KB at most with the ACL buffers given up.
The structural remainder (the library's 22 KB, the two task stacks' 7.9 KB)
needs other levers; moving the bond store's write off the host task would
free its 4 KB and is the next one worth measuring. The Tailscale hold reason
(vpn_manager) does not name this profile on purpose: 3 KB is no help against
a 30 KB floor.

**The NimBLE host task on a PSRAM stack (2026-11-01, lever 3 of
`internal/TASK_ble_tailscale_margin.md`).** The host task was the one BLE
stack that had to be internal, because the bond store writes NVS from it:
`ble_store_config.c` calls a persist function of IDF's `ble_store_nvs.c`
after every write or delete of its tables (a pairing, a bonded peer's CCCD
change, the round-robin eviction of the oldest bond), and that opens NVS,
writes the blob and commits. `ble_manager_store_nvs.c` wraps the six
persist functions this build compiles at link time (`CMakeLists.txt`, the
`--wrap` + `-u` idiom of ip4_routes) and runs the real one through
`flash_jobs_run()`, so the write lands on the flash worker with the host
task blocked on it, as it was blocked on its own write before. The store's
load (`ble_store_config_init()`, every table read from NVS) is wrapped the
same way, because the host calls it from its own task at every startup
(`ble_hs_pvcy_set_default_irk()` under `CONFIG_BT_NIMBLE_STATIC_TO_DYNAMIC`;
the first image without that wrap aborted there at 1 s of uptime, IDF's
assertion naming `nimble_host`). With that, `ble_manager_host_nimble.c`
(`ble_manager_gatt_nimble.c` until 2026-12-05, the file size rule)
creates the host task itself (`nimble_host`, 6 KB: the port's
`CONFIG_BT_NIMBLE_HOST_TASK_STACK_SIZE` 4 KB left 1028 B of headroom right
after a pairing in the first `blesec` run, the standard's line, so 2 KB
were added where they cost nothing; priority and core as
`esp_nimble_enable()`) on a PSRAM static with a static TCB, once for the
firmware's life: it runs
`nimble_port_run()` until `nimble_port_stop()` returns it, parks on a task
notification, and the next bring-up wakes it; `blm_gatt_stack_down()` waits
for the park before `nimble_port_deinit()`. Nothing is deleted or freed, so
the runtime restarts (interface_manager around an access-point station,
the config mode, the sleep path) race no task lifetime. The per-step line
reads `host task 0 B` now. A PSRAM stack's overflow is silent (standard
§2): the task's watermark is on `/api/status/tasks` (`stack_ext` true)
whenever Bluetooth is on, `blesec` reads it after the pairing (the ECDH of
LE Secure Connections is the deepest path the task runs) and `stackaudit`
asserts the placement. A persist the worker could not run (no internal RAM
for it) is reported to NimBLE as `BLE_HS_ESTORE_FAIL` with one W line: the
bond works for the session and is not persisted; `health.flash_jobs`
`refusals` counts it. Measured (`bleram`, 2026-11-01, the bench unit without
the dongle): Bluetooth costs **30.1 KB on Full and 27.0 KB on Lean** (34.6
and 31.5 KB the night before: 4.5 KB less on either profile, the host task's
stack and TCB no longer from the internal heap); `blesec` on the same image:
3924 B of headroom before a pairing, 3076 B after it, the pairing 5 jobs on
the worker, the reconnect after a reboot 33, 0 refusals, the bond persisted.

**The lever that did reach (2026-10-31 evening): `CONFIG_BT_CTRL_RUN_IN_FLASH_ONLY`**
(the firmware's `sdkconfig.defaults`), the controller's code in flash instead
of IRAM. On the ESP32-S3 every IRAM byte freed becomes an internal-heap byte:
measured +19.4 KB at idle (51.5 to 69.3 KB free), and Bluetooth itself got
cheaper (Full 34.6 KB, Lean 31.5 KB on that build), so a Lean device with
Bluetooth on has 37.9 KB free and Tailscale starts beside it (the first time:
`.\test.ps1 tspublic` PASS with Bluetooth on, 18.6 KB steady). The price, from
`blethru` with the station up: the 2M PHY about a quarter slower (notify 374
kbps, was 484; write 245, was 407; tunnels 333 to 380, were 456 to 512), 1M
unchanged; and the controller cannot run while the cache is off for a flash
erase (no auto-suspend on this flash chip), so a settings save or a firmware
update pauses the link for each erase; `blehttp`'s 512 KB uploads to the
internal flash over a live link still completed byte-exact with 0 link drops.

## The data pipe's drop counters (2026-11-18)

`ble_manager_pipe_drops(&rx_drops, &tx_drops)`: writes of the app that
found the subscriber's queue full, and chunks handed to
`ble_manager_send()` that found the transmit queue full, both since boot.
They stood in the session's log line only (`drops sub N tx N` at the
disconnect); `/api/bridges` now shows them as `losses` on the end of the
bridge that uses the `ble` jack.

## Stream channels (2026-09-21)

Besides the legacy data pipe (FFF1/FFF2, the bridge_manager `ble` jack)
and the CLI pipe, `ble_manager` hosts a bounded registry of **stream
channels**: a consumer registers `{name, uuid_out, uuid_in, rx_storage,
rx_size, on_event}` BEFORE `ble_manager_start()` (the GATT table is built
from the registry at start; `ble_manager_channel_lock()` freezes it) and
gets one notify + one write characteristic APPENDED to the FFF0 service
(handles of the legacy four stay stable for apps with a cached GATT
database). The pairs go into the table in the order of their UUIDs, not of
the registrations (`blm_channel_place()`, 2026-12-16): the motion sensor
starts before `ble_http`, and in the order of the starts its FFF9 moved FFF3
away from under every paired phone the moment live data was switched on
(found by `blehttp` behind `bleimu`: Invalid Handle at the subscribe).
Semantics: a reliable in-order byte stream, no framing here.

| Function | Contract |
|---|---|
| `ble_manager_channel_register(desc, &id)` | pre-start only; 16-bit UUIDs on the FFF0 base (odd out, even in); refuses duplicates / FFF1 / FFF2; `ESP_ERR_NO_MEM` + `E` when the registry (cap 6 since 2026-12-16, 4 before) is full (§12) |
| `ble_manager_channel_read(id, buf, n, timeout_ms)` | `>0` bytes, `0` timeout, `<0` link down or unknown id. Leftovers of a dropped link are discarded on the first read after it (a link generation counter; the reader resets its own StreamBuffer, which is the only legal place). 100 ms slices bound link-down detection. This is the `j2534_transport_t.read` contract verbatim |
| `ble_manager_channel_write(id, buf, n)` | MTU-chunked PDUs in the OUT mode the central selected with its CCCD among the owner's `out_modes` (`ble_manager_channel_out_mode`): **indications** (`blm_gatt_indicate_handle`: one in flight per link, each confirmed within `BLM_CHANNEL_TX_WAIT_MS` 30 s = the ATT indication timeout; a phone confirms only after the writes it already queued went out, so a 2 s budget stalled uploads) or **notifications** (`blm_gatt_notify_handle`, bounded ENOMEM retry inside the same 30 s, VHCI ingress gate; 2026-09-22, opt-in per channel because a notification has no end-to-end acknowledgement, so the owner's protocol must carry credits + a frame counter: ble_http v2 does, ble_j2534 stays indicate-only, and imu_manager's live data is notify-only with a counter and no credits, because a measurement that comes late is worth nothing); `n`, `-1` no secured link, `-2` timeout. Never from the BT host task. Counters `tx_notifications` / `tx_indications`, the live mode in `GET /api/ble` `channels[].out` |
| `ble_manager_channel_stats/capacity` | counters (`rx_overflow`, `tx_timeouts`, ...) and the `WICAN CAPS ble_ch=used/cap` line |

Events (`on_event`, BT host task, flag-and-wake only): `CONNECTED`
(unusable yet), `SECURED` (bytes flow), `DISCONNECTED`. Writes on a
channel are refused until the link is secured (`WRITE_ENC|WRITE_AUTHEN`
plus the software check). A full RX buffer answers *Insufficient
Resources* to write-with-response and counts `rx_overflow` for
write-without-response; the owner's protocol carries the flow control
(ble_http: CREDIT frames, both directions in notify mode; j2534: one
request pipelined at most). The GATT properties of an OUT characteristic
follow the descriptor's `out_modes` (0 = indicate only, the pre-2026-09-22
contract); the GAP `SUBSCRIBE` event (`blm_channel_on_subscribe`) records
the central's CCCD per channel, reset on disconnect (a bonded central's
CCCDs come back as `SUBSCRIBE reason=RESTORE`). The pure picker
`blm_channel_pick_out` (notify wins a `0x0003`, unsubscribed = indicate)
is host-tested. **The notification loss of 2026-09-21 (2 of 146 PDUs
counted by the host, never on air) was the CONTROLLER, not NimBLE**: with
`CONFIG_BT_CTRL_BLE_STATIC_ACL_TX_BUF_NB=0` the ESP32-S3 controller mallocs
each ACL TX buffer from the internal heap at transmit time and drops the PDU
silently when that fails, which on a device booting with ~8 KB free happened
in 7 of 24 notify downloads (btmon arbiter, 1-4 consecutive PDUs each).
`CONFIG_BT_CTRL_BLE_STATIC_ACL_TX_BUF_NB=12` (the Kconfig maximum, ~3 KB
internal at controller init) made 0 of 12 lose a PDU; gating on
`esp_vhci_host_check_send_available()` and 32/48 NimBLE mbuf blocks (PSRAM,
kept) did not. `ble_manager_gatt_tx.c` holds the notify/indicate primitives
(split out for the 700-line rule). **Cost:** the 12 static buffers take
3.2 KB of internal RAM at controller init (`WICAN MEM internal_free` at boot
with BLE on: 7991 -> 4787). At that level the bench DUT ran into the
internal-RAM cliff within minutes (`E httpd: Failed to post
esp_http_server event: ESP_ERR_TIMEOUT` every 2 s, the tunnel's loopback
requests failing with 502, `RAM Min free ever: 155 bytes`), so the bench DUT
now runs `wifi_manager.wifi_ram_profile = lean` (boot free 18403, +13.6 KB;
its own README recommends lean for WiFi + BLE). Any device that ships with
BLE on needs the same, or a smaller static count re-measured for drops.

Files: `ble_manager_channel.c` (registry, stack-agnostic),
`ble_manager_gatt_svc.c` (the NimBLE service table + access callbacks,
split out of `ble_manager_gatt_nimble.c` which keeps GAP/SM/adv/notify;
since 2026-12-05 the host's sync, its task and the stack's bring-up are
`ble_manager_host_nimble.c`, and that file keeps GAP and the security).
NimBLE only: the Bluedroid A/B backend stubs `blm_gatt_notify_handle()`
with `ESP_ERR_NOT_SUPPORTED`. `CONFIG_BT_NIMBLE_MAX_CCCDS` is 27 since
2026-12-16 (9 characteristics that can be subscribed x 3 bonds: the data
pipe, the CLI, Service Changed and the registry's 6; 16 before, which the
sixth would have passed; the Kconfig default 8 lost subscriptions).

Memory (estimated): registry + 6 `StaticStreamBuffer_t` ~1.1 KB internal
`.bss`, two indication semaphores ~180 B internal; the mutable FFF0 table
+ UUIDs + a 490 B RX scratch in PSRAM; the RX storage belongs to the
consumer (PSRAM). `GET /api/ble` (`ble_manager_http.c`) reports the link
and every channel's counters.

**Congestion fix (2026-09-21).** The former `s_congested` latch in
`notify_handle` was set on ENOMEM and cleared only by a successful
notify, while the IO layer's TX task never notified while it was set:
one overload (the slcan bench's 1000 fps flood) killed BLE TX for the
rest of the boot. It is now a self-expiring 5 ms window
(`s_congested_until`) that `blm_gatt_notify_handle()` feeds while it
retries with a bounded deadline (data/CLI pipes 100 ms, channels 2 s), and
it resets on connect / disconnect / host reset. The `E` line in the TX
task's pacing loop is a `D` (a data-path condition, §10). Regression
witness: `ble_slcan_bridge_test.py --flood` leg E.

## BLE 5 as settings: PHY + advertising sets (2026-09-21)

Descriptor v4 adds `phy` (`1m` default | `2m` | `coded` | `auto`) and
`advertising` (`legacy` default | `extended` | `both`); v3 configs migrate
by filling the defaults (`on_migrate` = fill-missing, pure). Design and
measurements: `TASK_ble5_phy_adv.md`. NimBLE's 5.0 feature set was already
compiled in (`CONFIG_BT_NIMBLE_50_FEATURE_SUPPORT`); the change compiles
extended advertising in once (`CONFIG_BT_NIMBLE_EXT_ADV=y`, 2 instances,
256 B max) and chooses at runtime:

| Piece | Where | Behaviour |
|---|---|---|
| advertising sets | `ble_manager_gatt_adv.c` (`blm_adv_configure/start/stop`) | instance 0 = the legacy PDU set (today's bytes), instance 1 = the extended set (flags + UUID + name + `MeatPi` in one PDU, connectable, primary 1M, secondary per `phy`). With `BLE_EXT_ADV` on NimBLE turns `ble_gap_adv_start()` into an ENOTSUP stub, so the legacy set also goes through the extended API (`legacy_pdu = 1`). All instances stop on connect (one central), the configured ones restart on disconnect / failed connect |
| PHY | `ble_manager_gatt_nimble.c` | `ble_gap_set_prefered_default_le_phy(mask, mask)` in `on_sync` for EVERY value (`1m` = 0x01 keeps a 2M-asking central on 1M; the controller itself starts the switch for the others); a host-side `ble_gap_set_prefered_le_phy()` follows on CONN_UPDATE / ENC_CHANGE only when the controller did not already switch; `BLE_GAP_EVENT_PHY_UPDATE_COMPLETE` logged at I (W when refused, never E); `blm_gatt_phy()` reads the live PHYs for `GET /api/ble` (`phy_tx`/`phy_rx`) |
| no Security Request at connect | `ble_manager_gatt_nimble.c` CONNECT | the legacy `esp_ble_set_encryption`-on-connect mirror is gone (2026-09-21): phones pair on first encrypted access anyway, and the peripheral-driven start broke Windows apps' custom pairing (WinRT `Failed`, no ceremony; the DUT saw ENOTCONN 2 s in). `pairing failed` now logs the SMP status at W |
| advertising TX-power AD | `ble_manager_gatt_adv.c` | the configured level, not `BLE_HS_ADV_TX_PWR_LVL_AUTO`: AUTO issues the legacy LE_Read_Advertising_Channel_Tx_Power HCI command, which the controller answers *Command Disallowed* once it runs the extended API (the first bench boot advertised nothing) |
| pure mapping | `ble_manager_pack.c` (`blm_ident_phy_mask`, `blm_ident_adv_mode`), host-tested | `1m`->0x01, `2m`->0x02, `coded`->0x04, `auto`->0x03, unknown->1M; `legacy`/`extended`/`both`, unknown->legacy |

Memory: extended advertising compiled in = +1.8 KB flash, 0 B static
internal RAM (measured 2026-09-21, `idf.py size` before/after; NimBLE's
allocations are in PSRAM here); the runtime instances add nothing while
`advertising = legacy`. The Bluedroid A/B backend ignores both settings
(1M, legacy) and reports `phy_tx/rx = 1` while connected.

## Bench blast route (2026-09-21)

`POST /api/ble/blast {"bytes":N,"chunk":490}` (`ble_manager_http.c`) is the
July `blast` console command as an HTTP route: a PSRAM-stack task pumps N
bytes of a counting pattern through `ble_manager_send()` onto the data pipe
(FFF1 notifications), yielding 2 ms whenever the TX queue is full, and
`GET /api/ble` reports `blast:{running,bytes,target,ms}`. Because it is an
`/api/*` route it is reachable through the BLE tunnel, so a central can
start it with WiFi handed over: the `notify` mode of `ble_central_bench`
does exactly that and counts what arrives. Not a product feature; a bench
source (one at a time, 409 while running).

## GATT backend: Bluedroid vs NimBLE (switchable, 2026-07-05)

The stack-facing layer is behind the `blm_gatt_*` contract, with two
implementations selected by the sdkconfig BT host choice (CMake picks
the file): `ble_manager_gatt.c` (Bluedroid) or `ble_manager_gatt_nimble.c`
with `ble_manager_host_nimble.c`
(NimBLE, `CONFIG_BT_NIMBLE_ENABLED` + `CONFIG_BT_NIMBLE_MEM_ALLOC_MODE_
EXTERNAL` so host allocs ride PSRAM). Same on-air contract either way --
UUIDs, byte-exact Device Info (incl. legacy NUL/padding), SC+MITM+BOND
static passkey, MTU 517, adv layout, conn-window request. Verified with
`tools/testbench/ble_ab.py` (pair, Device Info, CLI RTT, both pipes
through a `ble <-> obd0` bridge).

Measured on the composed main (WiFi STA+AP + mutual-TLS MQTT active --
coexistence throttles BLE in these numbers; the earlier 4.6 ms RTT bench
ran WiFi-off):

| | Bluedroid | NimBLE (EXTERNAL) |
|---|---|---|
| BLE start, internal RAM | 58,408 | **41,644** (-16.8K) |
| internal free after boot | 79,115 | **90,031** (+10.9K net) |
| firmware size | 1.98 MB | **1.80 MB** (-183K) |
| CLI RTT p50 (coex-loaded) | 226 ms | 390 ms |
| TX notify (coex-loaded) | 20.5 KB/s | 21.7 KB/s |
| pair / Device Info / pipes | PASS | PASS |

NimBLE mapping notes (in the file header too): no controller-credit API --
notify does a bounded ENOMEM retry feeding the congestion flag; no
per-CCCD permissions -- notify additionally refuses until the link is
secured; long CLI writes arrive reassembled.

**WiFi-state sweep (2026-07-05, meatpi asked)** -- CLI RTT p50, both
stacks, same bench:

| WiFi state | Bluedroid | NimBLE |
|---|---|---|
| APSTA + MQTT (first runs) | 226 ms | 390 ms |
| STA-only | 390 ms | 390 ms |
| WiFi OFF (`wifi --stop`; BLE is the sole radio user) | **195.0 ms** | **195.0 ms** |

Conclusion: the stacks are IDENTICAL in every condition (the day-one
226-vs-390 was run-to-run environment, not the stack). WiFi coex costs
~2x CLI RTT (195 -> 390 ms); the 195 ms radio-off floor is the bench's
write-with-response chaining across BlueZ connection events, not
firmware (the historic 4.6 ms figure measured the FFF2->FFF1 echo path
with the WiFi-off test app). `wifi --stop` (ephemeral, reboot restores)
exists for exactly this kind of isolation run.

**Re-run on the CLEAN bench (2026-07-05, TP-Link UB500 dongle: the
Pi's internal adapter, disabled since, was inflating every earlier RTT
number ~3x):**

| metric | Bluedroid | NimBLE (EXTERNAL) |
|---|---|---|
| CLI RTT p50, interface_manager suspends WiFi (product path) | 76.6 ms | 76.2 ms |
| CLI RTT p50, WiFi forced on (rules off, DUT coex) | 113.0 ms | 115.3 / 117.0 ms |
| TX notify, coex-loaded | 28.2 KB/s | 24.0 / 28.6 KB/s (par - RF run-to-run band) |

Same verdict, now on clean data: performance identical; NimBLE keeps
the default slot on memory (-16.8K internal) and flash (-183K).

## Throughput vs the esp-idf ble_throughput demo (2026-07-05)

meatpi: "the esp32 throughput BLE demo shows better numbers". Ladder
run on the clean bench (NimBLE, UB500), tuning one lever at a time:

| configuration | TX notify | CLI RTT p50 |
|---|---|---|
| product (`ios` profile), WiFi coex forced on (rules off) | 24-28.6 KB/s | 115 ms |
| + DLE forced (`ble_gap_set_data_len` 251) | **2.1 KB/s: collapse** | unstable connects |
| `android_fast` profile (15 ms interval), coex | 26.1 KB/s | 66.3 ms |
| **clean radio** (rules ON -> BLE connect suspends WiFi), `blast` over UART | **77.1 KB/s** | - |

Conclusions:

- **The gap is coex, not the stack.** With WiFi suspended (which IS the
  product path: interface_manager suspends STA/AP on a BLE connect)
  the same firmware does 77 KB/s, demo territory. The demo runs with
  no WiFi at all.
- **Connection interval helps RTT only** (115 -> 66 ms with
  `android_fast`); TX is airtime-bound under coex, so the interval
  lever doesn't move it.
- **DLE is harmful under coex**: forcing 251-byte LL packets collapsed
  TX 28 -> 2 KB/s and destabilised connects (long LL packets lose the
  coex arbitration). Reverted; do-not-retry note lives in
  `ble_manager_gatt_nimble.c`.
- Measurement notes: `blast N` (main_cli.c) pumps N bytes through
  `ble_manager_send`; fire it over **UART only**: BLE CLI lines run
  inline in the NimBLE host task, so a long command wedges the stack
  (GATT Unlikely Error; fix item filed: route BLE CLI through the
  cmdline dispatcher queue). Pi side: `tools/testbench/ble_blast.py`
  (passive subscribe + count). NimBLE logs an INFO pair per notify:
  console spam during blast, harmless.

## Status `ble` (2026-12-15)

The status provider `ble` ("Bluetooth client connected"; `${status.ble}`, event `status.changed {id:ble}`, event_manager README), in `ble_manager_status.c`. The getter is `ble_manager_is_connected()`; the hint (`event_manager_status_changed`; the dispatcher announces the edge) is left from `blm_core_on_connect()` and `blm_core_on_disconnect()`, which both GATT back-ends (Bluedroid and NimBLE) call after their link flag is set. New requirement: `event_manager`. Host tests unchanged.

## The scan arbiter (2026-12-28)

One passive scan for the whole firmware, for the add-ons first
(`addon_manager`, permission `ble.scan`; that README, "Bluetooth"). Nothing
else calls `ble_gap_disc()`; `ble_manager` owns the NimBLE host and GAP, a
caller only binds this API (`ble_manager.h`):

| Call | What |
|---|---|
| `ble_manager_scan_start(owner, params, cb, ctx)` | the scan, for `owner` (a name, `addon:<id>`, 23 characters at most). `params`: `interval_ms` and `window_ms` (0 = 100 and 30; interval 20..10240, window 3..interval), `active` (v1: false only), `dup_filter` (the controller's duplicate filter: **on, this build reports each device once per scan** (device-type duplicate filtering with no refresh period), so a beacon's repeats are never seen; off, the host task is called for every advertisement on air, from every device in range, each with a payload copy and the owner's callback: a busy place is hundreds a second, which the owner's C-side filter and rate limit have to absorb. An add-on gets off by default, 2026-12-28). `cb(adv, ctx)` runs on the NimBLE host task for every report, inline: it must copy and wake, never wait |
| `ble_manager_scan_stop(owner)` | ends it. A barrier: when it returns `cb` is not running and is never called again. ESP_OK when `owner` has no scan, ESP_ERR_INVALID_STATE when another owner has, or when called on the host task (refused and logged: the wait would be for itself). The wait for a report in flight has no limit (the callback only copies and wakes), with a W line each second while it waits |
| `ble_manager_scanning(owner, len)` | a scan runs, and whose |
| `ble_manager_scan_error()` | the sentence of the last refusal (a constant) |
| `ble_manager_is_running()`, `ble_manager_is_ready()`, `ble_manager_ram_profile()` | the stack runs (the setting is on and the start went through); it runs **and its host is in sync** (a scan can start; false while it comes up, during a host reset and while it goes down); the profile word |
| `ble_manager_set_state_cb(cb)` | one listener, a hint: link up or down, secured, the stack on or off, the host in sync (and again after a host reset), a scan begun or ended. Read the state again; `cb` must not block |

`ble_manager_adv_t`: `addr` (as printed: `addr[0]` is the first octet of
`aa:bb:cc:dd:ee:ff`), `addr_type`, `rssi`, `len` (0..31), `data` (the raw
legacy payload), `event_type`. A report with more than 31 bytes (an
extended one) is not given.

One scanner at a time. The scan is its own controller activity: it never
stops advertising or a phone link, and it is not restarted when Bluetooth
comes back (it ends with the stack, the owner is told through the state
hint, and asks again if it wants). The judgement is pure
(`ble_manager_scan_core.c`); the refusals, each with an error code and the
sentence the binding passes on:

| Why | Code | Sentence |
|---|---|---|
| no owner name | ESP_ERR_INVALID_ARG | `a Bluetooth scan needs an owner name` |
| Bluetooth off | ESP_ERR_INVALID_STATE | `Bluetooth is off (ble_manager.enabled)` |
| lean profile, or `ble_scan_cache` 0 | ESP_ERR_NOT_SUPPORTED | `scanning needs the full or custom Bluetooth RAM profile with a scan cache (ble_manager.ble_ram_profile), then a restart` |
| `active` asked | ESP_ERR_NOT_SUPPORTED | `active scanning is not available: passive only` |
| interval or window out of range | ESP_ERR_INVALID_ARG | `scan interval_ms must be 20..10240 and window_ms 3..interval_ms` |
| another owner scans | ESP_ERR_INVALID_STATE | `another owner is scanning: one Bluetooth scan at a time` |
| this owner scans | ESP_ERR_INVALID_STATE | `this owner is scanning already` |
| the host is not in sync yet | ESP_ERR_INVALID_STATE | `Bluetooth is starting: try again in a moment` |
| the stack is going down (a flag set under the lock in the shutdown, cleared when it is brought up again) | ESP_ERR_INVALID_STATE | `Bluetooth is stopping` |
| the controller already scans | ESP_ERR_INVALID_STATE | `a scan is already running in the controller` |
| a connection is being set up (NimBLE's own refusal; a start while the central's connect pauses the scan is taken, not refused, 2026-12-30) | ESP_ERR_INVALID_STATE | `Bluetooth is busy (a connection is being set up): try again in a moment` |
| any other host error | ESP_FAIL | `the scan could not start (NimBLE error N)` |
| the controller has no free activity | ESP_FAIL | `no free Bluetooth activity: a phone connection and advertising use them all` (the NimBLE code is in the log) |

The order of the checks is the order of the table down to the last host-side ones, which are the answer of `ble_gap_disc()` (out of memory or the controller's memory capacity error is the activity sentence). A scan never outlives the host: the shutdown ends it under the same lock, and an event of an old scan (a late `DISC_COMPLETE`) finds another generation in the one state word and does nothing. A report is handed to the callback only while the word says that scan (its generation) runs: after a stop, a host reset or a completion nothing reaches it, so freeing what it feeds is safe even when no stop barrier was needed. A host reset calls the listener; `on_sync` calls it again once the host is in sync. A scan that an owner holds is kept over the reset and started again after the sync ("When a scan ends under its owner"). The profile check reads
what the controller was started with (`blm_ctrl_applied()`), so a setting
changed since the boot does not count until the restart.

`GET /api/ble` has `scanning`, `scan_ext_dropped` and, while it runs, `scan_owner`. `ble_manager_scan_restarts()` counts the scans the arbiter started again by itself (a stub returns 0 without a scan). The add-ons share one scan as the owner `addons` (2026-12-28); while that owner runs `scan_addons` lists their ids, asked of addon_manager through `ble_manager_set_scan_users_cb(fn)` (`size_t fn(char (*ids)[BLE_MANAGER_SCAN_USER_LEN], size_t max)`, called on the HTTP task; no callback: no list).

**RAM.** The controller's own cost of a scan is measured on the device and
logged once, at the first start: `scan started for <owner> ...: internal
free <before> -> <after> B`. Not measured yet for this entry (no device in
this change); the scan is the controller's scan feature that the full and
custom profiles already carry, plus the report path (none of the add-on's
data is internal: that is `addon_manager`'s PSRAM).

Without Bluetooth in the build (`CONFIG_BT_ENABLED=n`) `ble_manager_off.c` stands in for the calls other components make: the scan answers ESP_ERR_NOT_SUPPORTED with `Bluetooth is not in this build`, `is_running` and `is_ready` are false, the profile `lean`, the listener a no-op.

**Tests** (`host_test/main/test_scan.c`, 13 tests, 50 in the suite): the
defaults (100/30, a short interval takes a window as long as itself), the
bounds (20, 10240, 3; one past each; a window past the interval; a window
alone past the default interval), every refusal in the order of the table,
the exact sentences, the error code of each, and the stopping refusal and its place in the order, the host-error sentences, the generation word (a late completion of an old scan changes nothing, a completion ends its scan once), the extended reports (legacy complete, incomplete, truncated, 32 bytes, an extended PDU's type), the pace of the log lines, and the 0.625 ms units
(100 ms = 160, the 3 ms floor = 4, the 10240 ms ceiling = 0x4000). The
NimBLE half (`ble_manager_scan.c`) runs on the device.

### Extended reports, and why a scan can end (2026-12-28, the car trial)

**Every report is an extended one on this build.** `CONFIG_BT_NIMBLE_EXT_ADV=y`
makes `ble_gap_disc()` run `ble_gap_ext_disc()`, and NimBLE then delivers
`BLE_GAP_EVENT_EXT_DISC` (with `ble_gap_ext_disc_desc`), never
`BLE_GAP_EVENT_DISC`: the first version handled only the second and the
add-on saw nothing. The arbiter handles both (the legacy one for a host
built without EXT_ADV). `blm_ext_report()` (pure, host-tested) turns a
descriptor into `ble_manager_adv_t`: a legacy PDU (the props' legacy bit)
keeps `legacy_event_type`; an extended one gets the nearest legacy type
(connectable and scannable 0, directed 1, scannable 2, else 3, scan
response 4). **Dropped, not truncated:** data that is not complete
(`data_status` incomplete or truncated) or longer than 31 bytes. They are
counted: `ble_manager_scan_ext_dropped()`, `GET /api/ble` `scan_ext_dropped`.

**When a scan ends under its owner** (2026-12-29). On the car the scan ended with reason 0 every few seconds while the Wi-Fi uplink was away (test images 1921 and 1922). Test image 1922 showed that these ends were host resets: NimBLE marks the host unsynced, completes the scan with reason 0, and only then calls `on_reset`. A controller can also end an extended scan that has no time limit (`ble_gap_rx_le_scan_timeout()`). NimBLE also aborts discovery for `ble_gap_preempt()` (a phone's identity written to the resolving list, the RPA timer). In this NimBLE `ble_gap_disc_complete()` always reports reason 0, so the reason does not tell these apart (the `preempted` mark in the log never shows). Either way, while the owner still holds the scan the arbiter starts it again with the same parameters, generation and callback, so the owner's state never says it stopped:

- **Off the host's callback:** an `esp_timer` (`blm_scan_rs`) runs the restart, because after a master failure NimBLE resets its master state once the callback returns, which would forget a scan started inside it.
- **Delay:** 20 ms, doubled for each end in a row that came under 1 s after its start, at most 2 s.
- **Stops:** a stop clears the callback and moves to another generation before its barrier. A restart counts itself in `s_in_cb` first and goes on only while both still say the scan is wanted, so either the barrier waits for it or it does nothing. A restart whose owner stopped meanwhile (a stop that came between its checks and `ble_gap_disc()`) cancels the scan it just started.
- **Host reset:** an end while the host is unsynced, and `on_reset` itself, keep the owner's scan (the word stays on) and wait for the host's sync. `on_sync` calls `blm_scan_host_synced()`, which arms the restart (20 ms). A restart that fires while the host is still unsynced waits for the sync too. A restart whose own command finds the controller not answering (`BLE_HS_ETIMEOUT_HCI`, `BLE_HS_ECONTROLLER`: NimBLE then queues a host reset) waits for that sync too. A restart that finds a scan already running (`BLE_HS_EALREADY`: the timer and the sync both armed one) counts it as started. That assumes nothing else calls `ble_gap_disc()` while an owner holds the scan; the central bench (`ble_central_bench`) does, so run it only with no add-on scanning. A stop or Bluetooth going down meanwhile cancels the wait. While it waits, `ble.state()` says `enabled` false and the add-on's `scanning` true, and no reports come.
- **Failure:** a restart that fails ends the scan as before, and the owner is told.
- **Log:** `scan for <owner> ended by the host after N ms (reason R[, preempted]): starting it again` and `scan for <owner> started again (N restarts since boot)`, each kind once in 10 s at most. On a host reset: `scan for <owner> paused: the host was reset (N since boot); it starts again after the reset`, once in 10 s at most (there is no `ended by the host` line for it). When Bluetooth goes down: `scan of <owner> ended: Bluetooth goes off`; that scan is not restarted.

A connection from a phone does not end discovery (a slave connection resets only a matching master connect), and our advertising restarts never touch the master state.

## The central (2026-12-30)

A generic Bluetooth LE central: an owner (`addon:<id>`, as in the scan arbiter) connects to a device, reads and writes characteristics by UUID, subscribes to notifications and is told when the link ends. `ble_manager` owns the NimBLE host, so it owns this too; the API (`ble_manager.h`, section "the central") knows nothing of add-ons. The first user is `addon_manager` (`ble.connect`). Open devices only: **a link never pairs and never bonds.**

| Call | What |
|---|---|
| `ble_manager_central_connect(owner, peer, timeout_ms, mtu, cb, ctx, &link, why)` | connects; the link number (1..`BLE_MANAGER_CENTRAL_MAX` = 2) comes back at once, UP or FAILED follows. `peer`: `addr` as printed (`addr[0]` is the first octet of `aa:bb:cc:dd:ee:ff`) and `addr_type` 0 public or 1 random. `timeout_ms` 1000..10000 is the host's own connect timeout. `mtu` 23..247 is a wish (below) |
| `ble_manager_central_disconnect(owner, link, why)` | ends it (a connect in progress is cancelled); DOWN (reason 0x16) or FAILED (`cancelled`) follows |
| `ble_manager_central_read(owner, link, svc, chr, &op, why)` | `ble_gattc_read_long`: values up to 512 bytes. READ follows |
| `ble_manager_central_discover(owner, link, &op, why)` | (2026-12-31) discovers everything the device has: all primary services and their characteristics. Queued like a read. DISCOVERED follows (below) |
| `ble_manager_central_write(owner, link, svc, chr, data, n, response, &op, why)` | 0..512 bytes. With response: `write_flat`, or `write_long` when the data does not fit MTU-3; without: `write_no_rsp_flat`, at most MTU-3 bytes. WRITTEN follows |
| `ble_manager_central_subscribe(owner, link, svc, chr, on, &op, why)` | writes the CCCD: notify, or indicate when that is all the characteristic has; off writes 0. SUBSCRIBED follows, then NOTIFY events |
| `ble_manager_central_end_owner(owner)` | every link of `owner` ended; the barrier of `ble_manager_scan_stop`: when it returns the owner's callback is not running and is never called again (no DOWN either). Never from the host task (refused and logged). A link that does not end within 2 s is forced |
| `ble_manager_central_links(owner)`, `ble_manager_central_error_text(status)` | links held (NULL: all); the words of an event's status |

**Discover everything (2026-12-31).** An owner talking to an unknown device must learn its services and characteristics before it can read, write or subscribe. `ble_manager_central_discover()` takes no UUIDs; it is queued like a read (the same queue of 4, the same owner and link checks and sentences, `ESP_ERR_NO_MEM` when the queue is full) and one `BLE_MANAGER_CEV_DISCOVERED` follows. `status` is 0 or one of the words the other requests use (`timeout`, `disconnected`, `bluetooth_off`, `failed`, `no_buffers`, `cancelled`). `data` points to an array of `ble_manager_disc_entry_t { kind, props, uuid[16], handle }` and `len` is the number of entries, valid only during the callback. `kind` is `BLE_MANAGER_DISC_SVC` (0) or `BLE_MANAGER_DISC_CHR` (1); `uuid` is in air order like the rest of the API (a 16 bit UUID on the Bluetooth base); `props` is the characteristic's GATT properties byte (0 for a service); `handle` is the service's start handle or the characteristic's value handle. The order is a service, its characteristics, the next service. **Limits:** `BLE_MANAGER_DISC_MAX_SVC` 24 services and `BLE_MANAGER_DISC_MAX_ENTRIES` 128 entries; past either the rest is dropped and the event has status 0 and `more` 1 (the new last field of `ble_manager_cev_t`, 0 for every other event; it is 1 exactly when something that exists was left out, so a device with exactly 24 services or 128 entries says 0). On the host task: `ble_gattc_disc_all_svcs`, then `ble_gattc_disc_all_chrs` per service (a service with no room for a characteristic is not asked); the callbacks only copy and ask the next step. Each host procedure has the host's own timeout, as in the other requests (`timeout`); a link lost or Bluetooth off mid-way ends it with the status the other requests get. **The cache of read, write and subscribe is not filled** (they plan their own steps by UUID; filling it would take a second copy of the list into a cache of 4 services of 16). The list is one buffer per link (about 3 KB each, 2 links) in PSRAM (`EXT_RAM_BSS_ATTR`): two links can each have a discovery running, so one shared buffer is not safe. The collector (limits, order, `more`) is pure: `ble_manager_central_disc.c` (`blm_disc_*`).

**Who may ask, and where the sentence goes (2026-12-30).** Every call that names a link takes the owner too, and a link that is not that owner's is refused as not open (`that Bluetooth connection is not open`): link numbers are reused at once, and a late event of one owner's old link must never let it reach another's. A refused call copies its sentence into `why`, the caller's own buffer of `BLE_MANAGER_CENTRAL_WHY` (96) bytes (NULL: not wanted); it was one string for all callers, which one owner could read while another's call wrote it (`ble_manager_central_error()` is gone).

`svc` and `chr` are UUIDs as 16 bytes in the order on the air (least significant byte first; a 16 or 32 bit UUID expanded onto the Bluetooth base), like `addon_uuid_t`. The op id each call returns is nonzero and comes back in the event; it is on the event of that request only.

**Events** (`ble_manager_cev_t`, inline on the Bluetooth host task: the callback copies and wakes, never blocks, never calls back in; `data` is valid only during the call): UP (`mtu` is the agreed one, after the MTU exchange or its failure), FAILED, DOWN (`reason` is the HCI reason; `status` is 0 or the cause, `pairing_refused` or `bluetooth_off`), READ, WRITTEN, NOTIFY (with the two UUIDs), SUBSCRIBED. A request that ends, and every one still waiting when the link goes, has an event with `status` 0 or a word: `timeout`, `not_found` (the UUID is not on the device), `disconnected`, `no_buffers`, `too_many_services`, `not_supported` (subscribe to a characteristic that can neither notify nor indicate), or the device's ATT error by name (`read_not_permitted`, `insufficient_authentication`, ..., `att_error` for an unnamed one). A FAILED connect says `timeout`, `no_room`, `cancelled`, `bluetooth_off` or `connect_failed` (with the HCI reason). Constants: `BLE_MANAGER_CERR_*`.

**Refusals** (the call returns the code and sets the sentence; judged in `ble_manager_central_core.c`, host-tested, in this order):

| Why | Code | Sentence |
|---|---|---|
| no owner name, or 24 characters or more | ESP_ERR_INVALID_ARG | `a Bluetooth connection needs an owner name` |
| no callback or no place for the link number | ESP_ERR_INVALID_ARG | `a Bluetooth connection needs an event callback and a link number to fill` |
| no address | ESP_ERR_INVALID_ARG | `a Bluetooth connection needs a device address` |
| address type other than 0, 1 | ESP_ERR_INVALID_ARG | `the Bluetooth address type must be 0 (public) or 1 (random)` |
| timeout out of range | ESP_ERR_INVALID_ARG | `connect timeout_ms must be 1000..10000` |
| mtu out of range | ESP_ERR_INVALID_ARG | `connect mtu must be 23..247` |
| Bluetooth off, stopping or the host not in sync | ESP_ERR_INVALID_STATE | `Bluetooth is off or not ready` |
| the lean profile (the controller was started with 2 activities or fewer) | ESP_ERR_NOT_SUPPORTED | `connections need the full Bluetooth RAM profile (Bluetooth settings)` |
| a link to that address exists | ESP_ERR_INVALID_STATE | `a Bluetooth connection to that device is open already` |
| 2 links are held (one being made counts) | ESP_ERR_NO_MEM | `2 Bluetooth connections are open already: the most add-ons can hold` |
| a connect is in progress | ESP_ERR_INVALID_STATE | `another Bluetooth connection is being made: try again in a few seconds` |
| the host or controller has no room (out of memory, memory capacity or connection limit) | ESP_FAIL | `Bluetooth has no room for another connection (memory profile)` |
| any other host error | ESP_FAIL | `the Bluetooth connection could not start (NimBLE error N)` |
| a request on a link number that is not open | ESP_ERR_INVALID_STATE | `that Bluetooth connection is not open` |
| ... not up yet, or ending | ESP_ERR_INVALID_STATE | `that Bluetooth connection is not up` |
| no service or characteristic | ESP_ERR_INVALID_ARG | `a Bluetooth request needs a service and a characteristic uuid` |
| a write over 512 bytes, or n > 0 without data | ESP_ERR_INVALID_SIZE | `a Bluetooth write is 0..512 bytes with its data` |
| a write without response over MTU-3 bytes | ESP_ERR_INVALID_SIZE | `too long to write without response` |
| 4 requests wait on the link | ESP_ERR_NO_MEM | `4 Bluetooth requests are waiting on this connection already` |

**One connect at a time, and the scan.** NimBLE refuses `ble_gap_connect()` while a discovery runs. The central therefore pauses the arbiter's scan for the connect (`blm_scan_pause()`, `ble_manager_scan_restart.c`): under the arbiter's lock every restart waits, and a start is taken but held (2026-12-30: it was refused `Bluetooth is busy`, which made the add-on engine end every add-on's scan when a join or leave landed in a connect's pause; now the owner holds the scan at once and `blm_scan_resume()` starts it, `blm_scan_start_act`, pure), a restart already past its check finishes first, and the controller's scan is cancelled. The owner's state, its parameters and its callback are not touched: it sees no change, as in the arbiter's own restart (and, as there, the controller's duplicate filter starts over: `ble_manager_scan_restarts()` counts it). `blm_scan_resume()` runs when the connect ends, which is the host's connect event (success or failure), a little before UP (the MTU exchange runs with the scan back): it starts the scan again from the arbiter's restart timer (20 ms), only if its owner still holds it. The pause and resume decisions are pure (`blm_scan_pause_act`, `blm_scan_resume_act`, `blm_scan_may_run`).

**MTU.** After the connect event the central calls `ble_gattc_exchange_mtu()`; UP is delivered when it ends, with the agreed MTU (the host's `ble_att_mtu()` when the exchange fails or the device started one first). The `mtu` argument is checked and otherwise a wish only: NimBLE has one preferred MTU for the whole host (`ble_att_set_preferred_mtu`, 517 in this build, set for the phone link in `ble_manager_host_nimble.c`) and changing it per link is not possible, so it is kept, and the agreed MTU is the smaller of 517 and the device's. **Timeout (2026-12-30):** UP is never delivered with an exchange outstanding. If the exchange has not ended 3 s after the connect event (a host callout on the host task, `BLM_CEN_MTU_TIMEOUT_MS`), the link is ended and the owner hears FAILED with `timeout` (logged at info: `central link N: no answer to the MTU exchange`; the address only at debug), and a late result of the exchange is ignored. The decision is pure (`blm_cen_mtu_timeout_act`, `blm_cen_mtu_result_ok`). The callouts are stopped and freed (`ble_npl_callout_deinit`) when the stack goes down, before `nimble_port_deinit()` frees the pool they live in, and before a link is freed by force; they are made again on next use.

**Requests.** One at a time per link, 4 waiting per link, run on the host task (a call queues the request and puts an event on the host's queue; events are never delivered inside the call that asked). Discovery is lazy and cached per link, 4 services of 16 characteristics: `ble_gattc_disc_svc_by_uuid`, then `ble_gattc_disc_all_chrs` of that service, then, for a subscribe only, `ble_gattc_disc_all_dscs` for the CCCD (0x2902). A UUID that is not on the device is not cached (asking again discovers again). A host procedure that the device never answers ends with `timeout` after the host's own 30 s procedure timeout, which also ends the link. A notification is matched to its characteristic by value handle; one for an unknown handle is dropped and counted (`GET /api/ble` `notify_dropped`). A value longer than 512 bytes is cut to 512.

**Never pair, never bond.** Each link has a GAP callback of its own: the phone link's (`ble_manager_gatt_nimble.c`) is not touched, and a central link's events never reach it. NimBLE answers a device's Security Request by starting a pairing by itself, so the application sees only its steps: `BLE_GAP_EVENT_PASSKEY_ACTION`, `BLE_GAP_EVENT_ENC_CHANGE` (any) or `BLE_GAP_EVENT_REPEAT_PAIRING`. At the first of them the link is ended (`ble_gap_terminate(..., BLE_ERR_AUTH_FAIL)`), DOWN carries `pairing_refused`, and the W line `central link to <addr> ended: the device asked to pair (not supported)` is logged. A repeat-pairing is answered with ignore. **Nothing of a central link is kept in the bond store (2026-12-30).** As the master NimBLE answers a Security Request with Just Works by itself, and the keys are stored after the encryption change, before our callback has ended the link, so the store itself is guarded (`ble_manager_central_store.c`, put on again at every `on_sync` because the host sets its store callbacks at every start): the write callback refuses to write our keys, its keys, a CCCD or its supported features for a peer that is a central link's and has no bond yet (matched by the connection's identity and over-the-air address, since the bond is stored under the identity address once the keys are known; the write call gives an address and no connection handle, so a bond that exists already, a phone's too, is never touched), and the status callback (which does get the connection's handle) refuses `BLE_STORE_EVENT_FULL` for a central link, so a full store (3 phones) never evicts a phone's bond for it. The old clean-up after the fact (deleting the peer's keys) is gone with the leak it could not close. The central never calls `ble_gap_security_initiate()`. **A peer can not reach the WiCAN's own GATT server through such a link:** its characteristics need an encrypted and authenticated link, which these links never get, and the pairing the phone path accepts (the passkey, the window) is its own callback's. The services that are open to any link (GAP, GATT, Device Information) are open to these too, as to any peer.

**Lifetime.** Bluetooth stopping ends every link first (`blm_central_stack_down()` in `ble_manager_stop()`, before the scan's end and the host's stop): DOWN with `bluetooth_off`, the slots free when it returns. A host reset: the host reports the disconnects and the failed connect before it calls `on_reset`, and it is out of sync by then, so a link that ends while `ble_hs_synced()` is false says `bluetooth_off` (not a normal end or `connect_failed`); `blm_central_host_reset()` takes what is left. A link that is ending (asked to, or the peer dropped) starts no request: a request that failed `disconnected` or `timeout` (the host ends the link after its procedure timeout) does not start the next one, and the rest of the queue is failed by DOWN; so no orphan procedure holds one of the host's 4 for 30 s. The **forced end** after 2 s (end_owner, stack down) runs on the host task (`blm_cen_on_host`), the only task that runs a link's requests, for the owner's links only; a connect in progress is cancelled with `ble_gap_conn_cancel()` and its connect-failed event frees the slot and resumes the scan (freed at once only when there is nothing to cancel, or the host is going). The `end_owner` barrier waits only for callbacks of its own owner (counted by the owner's name in a small table, `blm_cbt_*`: two callbacks at once, or a slot reused while a callback still runs, never hide one), at most 5 s (then it logs and goes on). The host-task call (`blm_cen_on_host`) gives its mutex back on every path: a call that has not started in time is taken back and never runs; one that started is waited for 5 s more and never run a second time from another task (`BLM_RUN_WEDGED`, logged). **Who may end links by force (2026-12-30, review fixes).** The answer says why a call did not run: `BLM_RUN_NEVER` = the host task serves no call (the stack is down), `BLM_RUN_BUSY` = the mutex was not got in time (an earlier call holds it and may still be in the host task) or the call was taken back unstarted. Only after a NEVER is the work done in line, on the caller's task; after a BUSY the caller waits and asks again (1 s, 2 s, 3 s) and, still busy, gives up with an E line and touches no link, so two tasks never run the forced end at once (`blm_cen_force_act`, pure). A link still held when the host stops is freed by `blm_central_host_stopped()`, called by `blm_gatt_stack_down()` after `nimble_port_stop()` and the host task's park. A forced end gives DOWN only for a link that was UP, FAILED for one that was connecting or in the MTU exchange, with the link's own cause (the MTU timeout's `timeout`) when it has one, else the call's (`blm_cen_force_event`, pure; a FAILED never carries 0: `disconnected`). The end of one link (`blm_cen_force_link`) carries the link's token and a slot whose generation changed meanwhile is left alone (`blm_cen_force_gen_ok`). The MTU timer's callout is only stopped by a forced end and deinitialised in one place, `blm_central_host_stopped()`, after the host task parked and before `nimble_port_deinit()` (its event may be queued while a forced end runs, and the ESP NPL port frees the event with the callout); its ready flag is atomic. **Review fixes 2026-12-30 (stability review).** The kick and host-call NPL events are deinitialised and cleared in the same place (`blm_cen_events_down()`, `ble_manager_central_host.c`, after `blm_cen_kick_enable(false)` made `s_kick_ready` false), only if they were made, and made again at the next bring-up: they were never deinitialised, which left a stale event in a freed pool after Bluetooth off and on. A GATT error in the MTU exchange that says the link is lost (`BLE_HS_ENOTCONN`, `BLE_HS_ETIMEOUT`; `blm_cen_mtu_err_is_link_loss`, pure) gives no UP: NimBLE fails the procedure before the disconnect event, whose handler sees a link still in the MTU state and reports FAILED (a failed connect), not UP then DOWN; any other error (the peer refuses the exchange) still goes up with the MTU it has. The slot's fields are reset inside the critical section that marks it CONNECTING, so a stack-down or end that lands right after keeps its cause. An event whose owner's callback table is full is logged at E level with its kind. A request to end a link that the host refuses (any answer but `EALREADY` or `ENOTCONN`) frees the link by force on the host task: DOWN `closed`, so the owner never keeps a frozen link. Sleep stops Bluetooth the same way. A DOWN or FAILED frees the slot before the owner hears of it, so it may connect again at once.

**Threads and memory.** The table (2 links) lives in PSRAM (`EXT_RAM_BSS_ATTR`, about 5 KB a link: the queue's 4 × 512 bytes of write data, the cache, a 512 byte read buffer); one critical section guards it and nothing is called inside it. Calls change the table and queue; everything that talks GATT runs on the host task. Nothing internal beyond the controller's activities that the host takes for a link (828 B each, the memory profile).

**Logs.** `central link N up for <owner> (MTU M)`, `central link N ended (reason 0x16[, cause]) after S s`, `central link N for <owner> failed: <word> (status 0x..)`; the address only at debug level, except in the pairing refusal.

`GET /api/ble` has `central: [{link, owner, addr_type, mtu, up_s, notify_dropped}]` (no address; `mtu` and `up_s` 0 while the link is being made). Without NimBLE (Bluedroid, or no Bluetooth in the build) `ble_manager_central_stub.c` refuses every connect (`Bluetooth connections need the NimBLE backend`, `Bluetooth is not in this build`). `ble_central_bench` is a separate bench role, not built together with this, and is not touched.

**Files.** `ble_manager_central_core.c`, `ble_manager_central_force.c` (pure; the forced end's decisions) and `ble_manager_central_disc.c` (pure; the discovery's collector, 2026-12-31), `ble_manager_central.c` (table, events, connect, the calls), `ble_manager_central_host.c` (the kick and the host-task call, their NPL events; moved out 2026-12-30), `ble_manager_central_gap.c` (GAP events, pairing refusal), `ble_manager_central_gatt.c` (requests, notifications), `ble_manager_central_life.c` (the owner's barrier, the stack's lifetime), `ble_manager_central_store.c` (the bond store guard), `ble_manager_central_sync.c` (pure: the callbacks in flight by owner, the state of the host-task call), `ble_manager_central_stub.c`, `ble_manager_central_private.h`. The scan arbiter's restart code moved out of `ble_manager_scan.c` (which had reached 700 lines) into `ble_manager_scan_restart.c` (`ble_manager_scan_priv.h` has the shared state, `g_sc`) with no change but the pause.

**Tests** (`host_test/main/test_central.c`, `test_central_data.c` and, 2026-12-31, `test_central_disc.c`, 30 tests, 80 in the suite): the discovery of everything: the collector's order (service, its characteristics, next service), a service with no characteristics, the properties and handles passed through, a 16 bit UUID in air order, the limits (exactly 24 services and exactly 128 entries are not a cut; the 25th service, the 129th entry and a ninth service after 128 entries set `more`; 127 entries do not), a cleared collector, and the request check of a request with no UUIDs (queued like a read: the queue of 4 refused with `ESP_ERR_NO_MEM`, link not open and not up with their sentences; a read still needs its UUIDs); the connect's bounds (timeout 999/1000/10000/10001, mtu 22/23/247/248, the owner's 23 and 24 characters, address types 0, 1, 2, 255), every refusal in its order with the exact sentence and the error code of each, the request checks (the queue's 3 and 4 waiting, a write of 512 and 513, a write without response at MTU-3 and one more, with and without data), the status words (every one, the ATT names, the unnamed and the out-of-range ones), the mapping of the host's numbers (timeout, not connected, ATT, HCI memory capacity and connection limit, the HCI reason), the CCCD value (notify, indicate, both, neither, off), the UUID expansion, the request queue (order, data per entry, wrap-around, the fifth refused, 512 bytes, op ids that skip 0), the discovery cache (4 services and 16 characteristics, the lookups by UUID and by handle), the plan of a request through every step (service, characteristics, descriptors, the CCCD, `not_found`, `not_supported`, `too_many_services`) the pause and resume decisions (and, 2026-12-30, that a start during the pause is held, not refused) and the MTU timeout's decision (it ends the link, FAILED `timeout`, only while the link waits for the exchange, not after UP or an end; a late result is ignored after it; an exchange error of `ENOTCONN` or `ETIMEOUT` is a lost link, no UP, any other error or none is not), the callbacks in flight by owner (two owners, the same owner twice, a leave with none, the table full) and the host-task call's states (taken back before it starts, not after; it starts once), the owner match of a link number (a request counts only on its owner's link), the statuses that end a link (no next request after them), the forced end's event (DOWN for UP only, FAILED for connecting and MTU, the link's cause before the call's, never status 0 on a FAILED), its generation match and its decision after the host task's answer (in line after NEVER, retry after BUSY, give up at the third) and the store guard's rules (a write for a central peer with no bond, and a FULL event for a central link, are refused; a write for a peer that is bonded already is not, everything else passes). The CCCD's discovery starts at the characteristic's value handle (the host asks from the next one) and keeps the first CCCD in the range, which ends before the next characteristic. The NimBLE half (`ble_manager_central*.c` but the core and `_force`) runs on the device and is not exercised yet: no device to connect to (2026-12-30); the first is the add-on's PC harness and then a RIDGID battery.


