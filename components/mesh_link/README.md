# mesh_link

**Research component (2026-12-09), private builds only, not upstream.** A
stock-firmware Meshtastic node on the WiCAN's USB host port becomes the
device's mesh radio. mesh_link speaks the node's protobuf stream API over
`usb_acm_cli`'s raw tap, authenticates text DMs, and hands accepted commands
to the rule engine as `mesh.cmd` events. Rules decide what a command does
(`script.run`, `mqtt.publish`, ...) and answer with the `mesh.send` action.
Nothing in it is specific to a car or a make.

Tested against: Heltec LoRa 32 V3 (CP2102, `usb_acm_cli`'s CP210x back-end)
running Meshtastic **2.8.1**. A RAK4631 (nRF52840) binds as CDC-ACM and
needs nothing more.

## Session with the node

| Step | What happens |
|---|---|
| port bound | `want_config_id = 69420`: config and channels **without the NodeDB** (~1.7 KB, 0.6 to 1.4 s on 2.8.1) |
| `my_info` | our node number |
| `config_complete_id == 69420` | state `ready` |
| `rebooted`, a re-attach, or 10 s without `config_complete` | a new handshake |
| ready, no TX for `heartbeat_s` | `ToRadio.heartbeat` |
| ready, but over 1 KB of text log since the last frame, or no frame for 15 min | **the session is lost**: a new handshake, `sessions_lost` +1. A node that rebooted (a remote admin reboot, its button) goes back to its text log, and a CP2102 board keeps the USB side up, so no detach is seen. Found on the bench 2026-12-09: before this fix the session stayed "ready" and deaf until the WiCAN rebooted. |

- **Queued packets:** the node keeps packets for a client that connects late, and they arrive right after the handshake.
- **All mesh traffic reaches the client** (30-45 packets / 90 s on the bench). The decoder skips everything but the few fields it needs, by protobuf tag, including FromRadio variants newer than the protobufs it was written against (2.8.1 sends field 19).

## The sync guard (review 2026-12-09)

The node streams other people's packet payloads raw, so a payload can carry a complete forged frame: `0x94 0xC3`, a length, a FromRadio "from the allowed sender, PKI, the pinned key, `LOCK <now>`". A reassembler that hunts for `0x94 0xC3` inside live data would parse it.

`ml_stream_*` (pure) therefore:

- **(re)syncs only at a quiet gap** of at least 500 ms (`ML_GAP_MS`). The node writes each frame in one burst: a 512 B frame takes 45 ms at 115200 baud, while its packets come seconds apart.
- **treats a lost byte as lost alignment.** Once synced, the stream is frames back to back, so one byte outside a frame, a bad length, or a full RX queue (usb_acm_cli may then have dropped a chunk) loses alignment. Every byte is then discarded until the next gap.
- **never resets the reassembler on a handshake.**
- **confirms at the end too (re-review 2026-12-09).** Bytes can also be lost before they reach mesh_link, silently (a UART overrun during a flash-write stall), and a quiet on the WiCAN's side is not proof of a boundary on the node's side. A frame that came out of misaligned data is always followed by the rest of the real frame it sat in: the node writes `id` and `rx_time` after the payload. That tail breaks alignment before the line goes quiet. So every text DM is **held** (up to 4 per burst) and runs only if, at the next quiet gap, the stream is still synced, between frames and in the same epoch (`ml_stream_confirm`). Cost: about 0.5 s of latency per command.
- **treats a frame that fails to decode as lost alignment.**

Only a `ready` session's packets reach the gate. `my_info` is taken only during a handshake. Host tests feed a stranger's broadcast that carries the forged frame (aligned, after a drop, after a stray byte, without a gap) and assert it never comes out.

While a tap owns the port, `usb_acm_cli` never feeds the NMEA reader, so a channel text holding `$GPRMC,...` cannot become the device's GPS fix.

## The gate (`mesh_link_auth.c`, pure)

A text DM to our node becomes a command only if:

1. **The sender is on `allow`.** Otherwise it is dropped silently: no reply, counted as `strangers`.
2. **It arrived PKI-encrypted** (`require_pki`, default on), and **with the pinned public key** when the sender has `key` set. A channel key proves nothing about the sender: anyone holding it can forge `from`, and channel encryption (AES-CTR) has no integrity check. A PKI DM is bound to the sender's key, and the node hands its client `pki_encrypted` and the sender's `public_key`.
3. **It parses as `WORD [args...] [epoch]`.** WORD is upper-cased; args are up to 47 characters. A last token of 9 or more digits is the epoch.
4. **WORD is in `open_cmds`** (no time needed; default `S,STATUS,PING`), **or it carries an epoch** that is:
   - within ±`window_s` of the WiCAN's clock;
   - not before this boot's first valid clock. A reboot empties the replay memory, and anything queued before it is stale. A command sent while the WiCAN slept is refused (`before_boot`), by design for now.
   - **strictly newer** than that sender's last accepted command (one timed command per second per sender), so a replay after its id left the seen ring still fails.
5. **(sender, packet id) has not been seen** (the last 16). The packet id is part of the PKI nonce, so a replay always carries the same id: the seen-list catches it inside the window, and the time catches it outside.
6. **WORD is in `commands`**, when that list is set (otherwise any word passes).

A command that would have to be cut (over 200 bytes, over 24 words, or over 47 characters of args) is refused as `format`, never run cut.

**Refusals:** a refused DM from an allowed sender raises `mesh.refused` and, when `reply_refusals` is on, gets a one-line DM back (`START refused: unknown_cmd`). The replies are limited to `format`, `unknown_cmd`, `no_clock` and `future`. `stale`, `replay` and `before_boot` are what a rebroadcast of a captured genuine packet produces, so answering them would let anyone make the car transmit on demand. **Exception: `not_pki` and `wrong_key`.** The sender is not proven then (anyone can put an allowed `from` on a channel packet), so those get no reply, no event and a debug log only; they are counted as `unproven`.

**Unpinned keys:** a sender without a pinned `key` is warned about at start. PKI then proves only "the key the node stored for that number", which the node learned from a NodeInfo, possibly a forged one. Pin every sender.

**The clock:** `boot_epoch` moves to "now" on every clock step of more than 5 s. An RTC that was behind at boot cannot leave a replay window open.

**Reason words:** `not_pki`, `wrong_key`, `format`, `unknown_cmd`, `no_clock`, `stale`, `future`, `before_boot`, `replay`.

## Settings (`"mesh_link"`, version 1; reboot to apply)

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `false` | start the task |
| `allow` | `[]` | up to 4 `{name, node ("!1a2b3c9c" or decimal), key (64 hex digits, or "")}` |
| `require_pki` | `true` | refuse DMs that are not PKI |
| `window_s` | `180` | 30 to 900 |
| `open_cmds` | `"S,STATUS,PING"` | words that need no time |
| `commands` | `""` | allowed words (`""` = any) |
| `reply_refusals` | `true` | answer a refused allowed sender |
| `heartbeat_s` | `300` | 60 to 900 |

- **The sender's key:** `GET /api/mesh` `recent[].key` shows the full public key of each recent DM, ready to paste into `key`.
- **Needs** `usb_acm_cli` `gps` or `console` on: that is what runs the port's RX task. `gps` is on by default.
- **The tap** takes one of the port's 2 subscriber slots. The other can be the `acm` bridge (a TCP route for the `meshtastic` CLI while testing), but only one API client should be talking at a time.

## Rule engine

- **`mesh.cmd`:** `from` ("!1a2b3c9c"), `sender` (its `allow` name), `cmd`, `args`, `t` (the epoch, 0 for an open command), `pki`.
- **`mesh.refused`:** `from`, `sender`, `cmd`, `reason`.
- **`mesh.send {to, text, ack?}`** (blocking worker):
  - `to` is "!hex", a decimal node number, an `allow` name, or `"last"` (the sender of the last accepted command);
  - `text` is template-expanded by the rule engine and cut to 200 bytes on a UTF-8 boundary.

### Commands as scripts: more commands than rules (2026-12-09)

The rule table holds 16 rules, so one rule per command does not scale. **One rule pipes every command into a script named after it:**

```json
{"name":"mesh_dispatch","on":"mesh.cmd","do":"script.run","with":{"name":"mesh_${cmd}"}}
```

`STATUS` runs `/data/scripts/mesh_STATUS.be`, `LOCK` runs `mesh_LOCK.be`, and so on. Adding a command means adding a script, plus its word in `commands`.

**What the script sees:** `evt_cmd`, `evt_args`, `evt_from`, `evt_sender`, `evt_t`, `evt_pki`.

**Berry bindings** (registered by mesh_link through `script_engine_register_text_binding()`, a generic hook in script_engine):

- `mesh_reply(text)`: a DM (up to 200 bytes) to the sender of the last accepted command. true when sent, nil when not.
- `mesh_send(to, text)`: a DM to "!hex", a decimal node, or an allow name.
- `value(name)`: any value a rule template sees (`autopid.SOC`, `battery.voltage`, `time.iso`); nil when unknown. Added to script_engine for every script, not only mesh ones.

A word with no script gets no answer: keep `commands` in step with the scripts, so an unknown word is refused (`unknown_cmd`) with a reply.

```berry
# mesh_STATUS.be
def v(name, unit)
  var x = value(name)
  if x == nil return '?' end
  return x + unit
end
mesh_reply('SOC ' + v('autopid.SOC', '%') + ' 12V ' + v('battery.voltage', 'V'))
```

### Telemetry over the mesh (`report`, 2026-12-09)

Many values in ONE packet, for when the Wi-Fi pipe (the `ha_webhooks` push) is down.

**Settings:**
- `report`: a dictionary, comma-separated `NAME/resolution[/4]`; ids are the positions.
  - A plain name is an AutoPID parameter; its age comes from the sample time.
  - A dotted name is any template value (`battery.voltage`).
  - Refused when the frame could exceed 200 bytes.
- `report_to`: an allow name or a node.

**Frame** (`mesh_link_report.c`, pure; the Python reference is `tools/wican_mesh_frame.py`):
- `'W' 1`, a CRC-16 of the dictionary, sequence, epoch, flags;
- then per value: id + age in minutes + int16/int32 = round(value / resolution);
- values with no reading are left out.

It goes out as a want_ack DM on Meshtastic's private port (256).

**Triggers:**
- the action `mesh.report {to?}`, e.g. a rule on a timer while `${wifi.connected}` is false;
- the Berry `mesh_report([to])`, which returns `"sent 77 B seq 12"` (so a `REPORT` command is a 1-line script);
- `POST /api/mesh/report {to?}`.

**Status:** `stats.reports`, `report_errors`, `last_report_bytes`.

**Home side:** the Home Assistant blueprint `ha/wican_mesh_telemetry.yaml`.
- It needs the Meshtastic integration, connected to a node on the same mesh.
- It decodes the frame with the same report list (pasted into the blueprint) and fires the event `wican_mesh_telemetry` with `values` and `ages_min`.
- It checks the frame's hash against the pasted list and refuses a frame made from another list ("report list mismatch").
- With a webhook URL set, it posts `{autopid_data, status}` to the `wican` integration's own webhook, so the WiCAN's usual sensors update over LoRa too. Sensors not in the frame keep their last values. `battery.voltage` goes in as `status.batt_voltage`; other dotted names only reach the event.

The webhook call needs this once in `configuration.yaml`:

```yaml
rest_command:
  wican_mesh_forward:
    url: "{{ url }}"
    method: POST
    content_type: "application/json"
    headers:
      X-Forwarded-For: "{{ device_ip }}"
    payload: "{{ body }}"
```

- The URL must reach Home Assistant at its own network address, not `127.0.0.1`.
- That address must be a trusted proxy (`http: use_x_forwarded_for: true`, `trusted_proxies`). Then the integration sees the WiCAN's address in X-Forwarded-For and does not take the post for a device that moved.

Home Assistant's Meshtastic events do not say whether a packet was a PKI DM. So HA cannot prove a frame came from the WiCAN's node; anyone on the same channel who knows the node number could send fake telemetry. It is read-only data, never a command; the WiCAN's own command gate checks PKI and the pinned key.

### Single rules

Examples:

```json
{"name":"mesh_status","on":"mesh.cmd","match":{"cmd":"STATUS"},"do":"mesh.send",
 "with":{"to":"${from}","text":"SOC ${autopid.SOC}% 12V ${battery.voltage}"}}
{"name":"mesh_lock","on":"mesh.cmd","match":{"cmd":"LOCK"},"script":"volt_lock"}
{"name":"mesh_reply","on":"script.done","do":"mesh.send",
 "with":{"to":"last","text":"${value}"}}
```

`script.done` carries only `value`, not the script's name. A script that
answers over the mesh emits its own outcome (`emit('script','done','value',
'LOCK ok')`). This one rule then relays every script's `done` to the last
command's sender. Scripts that also run outside the mesh should emit
something that is harmless to relay, or the rule should `match` a prefix.

A Berry script started by a `mesh.cmd` rule sees `evt_from`, `evt_cmd`, `evt_args`, `evt_t`.

## HTTP

- **`GET /api/mesh`:**
  - `enabled`, `state` (`off|wait_port|handshake|ready`), `node`, `clock_valid`, `boot_epoch`, `allowed`;
  - `stats` {frames, decode_errors, synced, desyncs, discarded_bytes, rxq_full, held_voided, held_full, packets, dms, accepted, refused, strangers, unproven, sent, send_errors, handshakes, heartbeats, sessions_lost};
  - `recent` (the last 8 DMs to our node, newest first: `age_s`, `from`, `id`, `pki`, `key`, `cmd`, `verdict`).
- **`POST /api/mesh/send {to, text, ack?}`:** `{ok, id}`. 409 with no node session; 400 for a bad `to` or no text.

## Files

| File | Contents |
|---|---|
| `mesh_link.c` | the task, the session, the gate's glue, sends, status |
| `mesh_link_pb.c` | framing and the minimal protobuf walker (pure) |
| `mesh_link_auth.c` | the gate (pure) |
| `mesh_link_settings.c` | the settings |
| `mesh_link_events.c` | the event source and action |
| `mesh_link_http.c` | the HTTP routes |
| `mesh_link_status.c` | the `GET /api/mesh` document, from an engine snapshot |
| `mesh_link_report.c` | the telemetry frame and its report list (pure) |
| `mesh_link_report_send.c` | a frame from live values, its ACK and retries |
| `tools/wican_mesh_frame.py` | the reference codec of the frame (encode, decode) |
| `ha/wican_mesh_telemetry.yaml` | the Home Assistant blueprint that decodes the frame |

## Memory footprint (estimated)

- **PSRAM:**
  - the 6 KB task stack;
  - the 512 B frame reassembly buffer;
  - the 516 B TX frame;
  - the 24 × 130 B RX queue store;
  - the 4 × 520 B held-DM store;
  - the auth state (16-entry seen ring), the decoded frame, the 8-entry recent ring (~0.4 KB);
  - the config (~0.3 KB, twice: applied + validate scratch).
- **Internal:** the TCB, the queue control block, two mutexes.
- **Stack peaks:** `parse_text` (~0.5 KB) and the status JSON.
- **Heap:** none per packet; cJSON only in the HTTP status.
- **Flash writes:** none (settings are the manager's).

## Tests

Host suite (`host_test/`, 24 tests):

- **the sync guard:** a stranger's broadcast carrying a forged frame gives one frame aligned, nothing without a gap, nothing after a drop right before the forged bytes, nothing after a stray byte or a bad length, a gap mid-frame restarts clean, and a silent hole that lets the forged frame out at the stream level is caught by the end-of-burst confirm;
- **framing:** frames among log text, a stray 0x94, a too-long length resynced, an empty frame, 0x94 0x94 0xC3;
- **decode of real 2.8.1 frames:**
  - a PKI DM with its key;
  - HA's DM;
  - a routing ACK;
  - `my_info`, `config_complete`, `rebooted`, `queueStatus`;
  - FromRadio field 19, unknown to the protobufs: skipped;
  - every prefix of a truncated frame, with the payload pointer kept inside the buffer;
  - a group wire type refused;
- **encoders byte-exact against the official Python protobufs:** `want_config`, heartbeat, a text DM with ACK, a 200-byte broadcast on channel 2; the length and capacity refusals;
- **the gate:**
  - timed and open commands;
  - args;
  - not-for-us cases (a `ready` session only, in the engine);
  - stranger, not PKI, wrong key, short key, PKI optional;
  - format;
  - unknown word, and an empty list = any word;
  - no clock, the window edges (±180 s accepted, ±181 s refused);
  - before boot, same-id replay, an older or equal time under a new id, per-sender times;
  - a replay after its id left the seen ring;
  - commands that would be cut (args over 47 characters, 25 words, over 200 bytes);
  - the seen ring wrapping;
- **node / key parsing.**

Run: `~/wican/hosttest.sh mesh_link <tree>` on the build box.
