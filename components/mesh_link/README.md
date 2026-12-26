# mesh_link

> **Using it (flash, set up the radio, configure, Home Assistant):** see
> `MESH_LINK.md` in the wican-fw fork
> (https://github.com/overkillthemighty/wican-fw/blob/volt-build/MESH_LINK.md).
> This README is the technical reference.

**Research component (2026-12-09), not MeatPi firmware and not upstream.** A
stock-firmware Meshtastic node on the WiCAN's USB host port becomes the
device's mesh radio. mesh_link speaks the node's protobuf stream API over
`usb_acm_cli`'s serial claim, authenticates text DMs, and hands accepted commands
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
- **treats a lost byte as lost alignment.** Once synced, the stream is frames back to back, so one byte outside a frame, a bad length, or a full RX queue (the claim's rx may then have dropped bytes) loses alignment. Every byte is then discarded until the next gap.
- **never resets the reassembler on a handshake.**
- **confirms at the end too (re-review 2026-12-09).** Bytes can also be lost before they reach mesh_link, silently (a UART overrun during a flash-write stall), and a quiet on the WiCAN's side is not proof of a boundary on the node's side. A frame that came out of misaligned data is always followed by the rest of the real frame it sat in: the node writes `id` and `rx_time` after the payload. That tail breaks alignment before the line goes quiet. So every text DM is **held** (up to 4 per burst) and runs only if, at the next quiet gap, the stream is still synced, between frames and in the same epoch (`ml_stream_confirm`). Cost: about 0.5 s of latency per command.
- **treats a frame that fails to decode as lost alignment.**

Only a `ready` session's packets reach the gate. `my_info` is taken only during a handshake. Host tests feed a stranger's broadcast that carries the forged frame (aligned, after a drop, after a stray byte, without a gap) and assert it never comes out.

While mesh_link holds the port's claim, `usb_acm_cli` never feeds the NMEA reader, so a channel text holding `$GPRMC,...` cannot become the device's GPS fix.

## The gate (`mesh_link_auth.c`, pure)

A text DM to our node becomes a command only if:

1. **The sender is on `allow`.** Otherwise it is dropped silently: no reply, counted as `strangers`.
2. **It arrived PKI-encrypted** (`require_pki`, default on), and **with the pinned public key** when the sender has `key` set. A channel key proves nothing about the sender: anyone holding it can forge `from`, and channel encryption (AES-CTR) has no integrity check. A PKI DM is bound to the sender's key, and the node hands its client `pki_encrypted` and the sender's `public_key`.
3. **It parses as `WORD [args...] [epoch]`.** WORD is upper-cased; args are up to 47 characters. A last token of 9 or more digits is the epoch.
4. **WORD is in `open_cmds`** (no time or code needed; default `S,STATUS,PING`; trailing digits stay args), **or it carries an epoch** that is:
   - within ±`window_s` of the WiCAN's clock;
   - not before this boot's first valid clock. A reboot empties the replay memory, and anything queued before it is stale. A command sent while the WiCAN slept is refused (`before_boot`), by design for now.
   - **strictly newer** than that sender's last accepted command (one timed command per second per sender), so a replay after its id left the seen ring still fails.
5. **(sender, packet id) has not been seen** (the last 16). The packet id is part of the PKI nonce, so a replay always carries the same id: the seen-list catches it inside the window, and the time catches it outside.
6. **WORD is in `commands`**, when that list is set (otherwise any word passes).

**Challenge codes (2026-12-10, research fork):** a person on a phone cannot type an epoch, so a timed word may instead be answered with a code. Only an allowed sender whose DM passed step 2 gets here (strangers, `not_pki` and `wrong_key` keep their silent handling).

**Threat model:** an attacker can record every PKI DM of the owner and replay it at will. The packet id is in the clear, and the 16-entry seen ring is shared by all senders and evicts, so a replay under the same id is caught only for a while. Every rule below bounds what a replay buys. **Replays can lock a sender out of codes** (three replayed wrong answers do it), but they can never run anything: the owner then uses the epoch form (below), and an accepted epoch command (for example from Home Assistant) or a restart of the WiCAN clears the lockout.

| Rule | What it bounds |
|---|---|
| 6-digit code (`esp_random() % 1000000`, printed `%06u`), never one of the sender's last 16 codes | a blind guess is 1 in 10^6, and an old code is never valid again |
| 3 consecutive counted bad answers lock the challenge path for that sender: 10 min, doubling per lockout (10, 20, 40 min ... capped at 24 h) | guessing. While locked, requests and answers issue no code and run nothing (`locked`, `stats.challenges_locked`) |
| the lockout is announced once: `too many wrong codes: codes are locked for N min, wait and then send the command word again` (N rounded up), under the 20 s reply gap, even with `reply_refusals` off; further contact while locked is silent | a locked owner is told why, a flood gets one line |
| an accepted answer or epoch command clears the bad counter and ends a running lockout, but **keeps the escalation level**; the level drops by one for every 24 h without a counted bad answer from that sender, counted from the end of the last lockout (so a capped 24 h lockout does not decay the moment it ends) | an attacker cannot reset the escalation by letting the owner succeed in between, and a quiet sender is forgiven |
| only an answer of exactly 6 digits counts toward the lockout (a shorter or longer token is still `bad_code`, with a reply under the gap) | a typo cannot lock the owner out |
| a bad answer does not spend a pending code | a replayed old answer cannot burn the owner's live code; it only counts toward the lockout |
| up to 4 pending codes per sender, one per word (the least recently used goes, an expired one first) | a replayed request for another word cannot kill the live code of this word |
| a request while the same word and args have a live code re-sends that code (its 120 s do not restart) | a replayed request cannot replace the owner's code with a new one |
| **every** reply to an allowed sender (code, re-sent code, `bad_code`, lock notice, and the gate's `format`, `unknown_cmd`, `no_clock`, `future`) is at most one per 20 s per sender (so an epoch-path mistake right after a code request gets no refusal text); beyond it silent (`rate_limited`, `stats.challenges_limited`); the packet is remembered so an immediate repeat is `replay` | a replayed capture cannot make the car transmit more than once per 20 s per sender |
| at most one accepted open command per sender per 10 s, whatever the word; a second inside 10 s is silent (`rate_limited`, counted), independent of the 20 s reply gap | a replayed `STATUS` (or any open word) runs at most once per 10 s per sender. **Worst case per sender: one open-command run per 10 s, plus one challenge-path reply per 20 s** |
| the lockout covers the challenge path only | the epoch form (`WORD [args] <unix time>`, for automations) still works while locked out |

- `lock` (a timed word, no time): no `mesh.cmd`; the reply is exactly the answer to send back: `LOCK 482193` (the word as the gate upper-cases it, then the args if any, then the code: `ECHO hello 482193`; `stats.challenges`). The person pastes it back or sends just the code. The code is valid 120 s, single use, bound to (sender, word, args exactly as parsed). A re-sent code uses the same format.
- `lock 482193` (or `echo hello 482193`): when the sender's pending, unexpired code for that word matches, with the same args, the command runs like an open one (`t` is 0) and the code is consumed. Otherwise `bad_code` (reply `LOCK refused: wrong or old code, ...`, when `reply_refusals` is on).
- **A bare code (2026-12-10):** a DM that is only a 6-digit number (spaces trimmed) from an allowed, proven sender is matched against that sender's **most recently issued live slot only** (the newest unexpired, unused code, whatever its word), so one code is tested per guess. A match: that slot's word and args run (`mesh.cmd` with that `cmd` and `args`, `t` is 0), the slot is consumed and the reply gap cleared, like a full answer. Any other number (an older slot's code, a used, expired or another sender's code, nothing pending): `bad_code`, counted toward the lockout, replied once per 20 s as `CODE refused: bad_code`. The full form `WORD [args] CODE` still matches its own word's slot, whatever its age. While locked a bare code is handled like any answer (silent, one notice per lockout). The seen ring applies first. A bare number of any other length is what it was before (an unknown word, or a word when `commands` is empty). **Do not use an open command word that is exactly 6 digits:** it would be read as a bare code.
- **An accepted answer clears the 20 s gap**, so `lock`, its code, then `unlock` seconds later gets its code at once. A bad answer does not.
- **Locked state and pending codes are RAM only:** a reboot clears them.
- The (sender, packet id) seen ring applies first to every DM, requests and answers included.
- Expiry and the gaps use a monotonic microsecond clock (`esp_timer_get_time()`), not the wall clock: neither a request nor an answer needs a valid clock.

**The last token of a timed word's args:**

| Last token | Code pending for this sender and word | Nothing pending |
|---|---|---|
| exactly 6 digits | an answer (a wrong one counts toward the lockout) | an answer attempt: `bad_code` (counts) |
| the whole DM is exactly 6 digits (no word) | a bare code: matched against the sender's newest live slot only; a miss is a counted `bad_code` (`CODE refused: wrong or old code, ...`) | the same: `bad_code` |
| 1 to 5 or 7 to 8 digits | an answer (`bad_code`, not counted) when the pending code has args and the args before the token are the same; with other args, or a pending code without args (`START` then `START 10`), a new request with all of them (the owner changed their mind) | an arg: a request, e.g. `START 1500` |
| 9 to 12 digits | the epoch (the path above, unchanged) | the epoch |
| 13 or more digits, or not all digits | an arg | an arg |

An open command never reads a code: its trailing digits stay args. (An open word of exactly 6 digits is the exception above: a lone one is a bare code.)

Before any of this, trailing `.`, `,`, `!`, `?` and spaces are stripped from the whole DM (phone keyboards add them): `LOCK 482193.` and `482193.` work. Punctuation inside the text is untouched.

A command that would have to be cut (over 200 bytes, over 24 words, or over 47 characters of args) is refused as `format`, never run cut.

**Refusals:** a refused DM from an allowed sender raises `mesh.refused` and, when `reply_refusals` is on, gets a one-line DM back in plain words (`START refused: no such command`; the machine words below stay in the event and the `recent` list). The texts: `format` "could not read the command", `unknown_cmd` "no such command", `no_clock` "no clock yet, send just the word for a code", `future` "your clock is ahead, send just the word for a code", `bad_code` "wrong or old code, send the word for a new code". The replies are limited to `format`, `unknown_cmd`, `no_clock`, `future` and `bad_code`, and every reply to a sender shares one 20 s gap (see "Challenge codes"). `stale`, `replay` and `before_boot` are what a rebroadcast of a captured genuine packet produces, so answering them would let anyone make the car transmit on demand. **Exception: `not_pki` and `wrong_key`.** The sender is not proven then (anyone can put an allowed `from` on a channel packet), so those get no reply, no event and a debug log only; they are counted as `unproven`.

**Unpinned keys:** a sender without a pinned `key` is warned about at start. PKI then proves only "the key the node stored for that number", which the node learned from a NodeInfo, possibly a forged one. Pin every sender.

**The clock:** `boot_epoch` moves to "now" on every clock step of more than 5 s. An RTC that was behind at boot cannot leave a replay window open.

**Reason words:** `not_pki`, `wrong_key`, `format`, `unknown_cmd`, `no_clock`, `stale`, `future`, `before_boot`, `replay`, `bad_code`; in the `recent` list also `challenge` (a code was issued, not a refusal), `rate_limited` (a reply held back by the 20 s gap, or a second open command inside 10 s; silent) and `locked` (challenge path locked out; the first contact of a lockout gets the one notice, the rest is silent).

## Settings (`"mesh_link"`, version 2; reboot to apply)

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `false` | start the task |
| `allow` | `[]` | up to 4 `{name, node ("!1a2b3c9c" or decimal), key}`, where `key` is the sender's public key; **`key` is required while `require_pki` is on** (an empty key means "any key" only with `require_pki` off) |
| `require_pki` | `true` | refuse DMs that are not PKI, and send every unicast PKI-only (see "PKI-only sends") |
| `window_s` | `180` | 30 to 900 |
| `open_cmds` | `"S,STATUS,PING"` | words that need no time |
| `commands` | `""` | allowed words (`""` = any) |
| `reply_refusals` | `true` | answer a refused allowed sender |
| `heartbeat_s` | `300` | 60 to 600 (the node drops a serial client after 15 min of silence) |
| `report_port` | `256` | 256 to 511 except 257 (the assigned ATAK_FORWARDER, refused: `report_port 257 is Meshtastic's ATAK_FORWARDER; use 256 (PRIVATE_APP) or 258 to 511`): the PortNum of a report (2026-12-10) |

- **The sender's key (2026-12-26):** paste it as the Meshtastic app shows it (Security > Public Key: base64, 43 characters and `=`), or as 64 hex digits. Spaces around it are ignored, and URL-safe base64 (`-`, `_`) is accepted too. `GET /api/mesh` `recent[].key` shows the full public key of each recent DM in hex, also ready to paste.
- **Key required (2026-12-10):** with `require_pki` on, an `allow` item with an empty `key` is refused when the settings are saved: `allow "<name>": key required while require_pki is on (Security > Public Key in Meshtastic)` (the worst case, a 15-character name, fits the settings manager's 128-character error buffer).
- **Upgrading from settings version 1 (2026-12-10):** the section is now version 2, with a migration. The settings manager answers a stored document that fails validation with the DEFAULTS, which would wipe `enabled`, `allow` and `report`, so the stricter rules are applied by the migration instead: `heartbeat_s` above 600 becomes 600, and while `require_pki` is true (or absent, the default) every `allow` item with an empty key is **dropped** (fail closed: a sender nobody pinned is not let in). Two rules added while the section was still version 1 are applied the same way: an `allow` item with a reserved name (`last` or a node id) is dropped whatever `require_pki` says, and `report_port` 257 becomes 256. One WARN per dropped item (`allow "x" dropped at the upgrade: <why>; ...`). Everything else in the document is kept; pin the key and add the sender again. With `require_pki` off, keyless items stay.
- **The port (2026-12-17):** at start mesh_link takes `usb_acm_cli`'s serial claim (`mesh_link_port.c`: owner `mesh_link`, any device, VID:PID 0:0, no gap marking: the task finds frame boundaries itself, as before) and gives it back at stop. The claim runs the port's RX task whatever `gps` and `console` say, a CDC-ACM node and a CP210x one alike. While mesh_link holds it nothing else reads or writes the device: the NMEA reader is paused, the `acm` bridge refuses subscribers and sends, and an add-on's `serial.open()` answers `owned:mesh_link`. Writes are the claim's, 3 s a 64-byte chunk as the tap's were; unplug and replug are seen as before, through `usb_acm_cli_connected()`, and the claim stays across them.
- **`console` must be off.** `usb_acm_cli` refuses a claim while its ESPNetLink console switch is on (the port is that console's then): mesh_link logs `the USB serial port is the ESPNetLink console's (usb_acm_cli console on): no node session` and does not start. Before 2026-12-17 mesh_link read the port through a raw tap that shared it with the `acm` bridge (a TCP route for the `meshtastic` CLI while testing); that route is closed while mesh_link runs. Disable mesh_link to use it.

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

It goes out as a want_ack, PKI-only DM on the port `report_port` names (default 256).

**The report port (2026-12-10):** 256 is Meshtastic's shared `PRIVATE_APP` port, used by anyone's private payloads. A deployment that shares its mesh can set `report_port` (256 to 511) to another number in the private range; the blueprint has the same `port` input. An official number can be requested from meshtastic/protobufs (`portnums.proto`).

**Triggers:**
- the action `mesh.report {to?}`, e.g. a rule on a timer while `${wifi.connected}` is false;
- the Berry `mesh_report([to])`, which returns `"sent 77 B seq 12"` (so a `REPORT` command is a 1-line script);
- `POST /api/mesh/report {to?}`.

**Status:** `stats.reports`, `report_errors`, `last_report_bytes`, `pki_refused`.

**Home side:** the Home Assistant blueprint `ha/wican_mesh_telemetry.yaml`.
- It needs the Meshtastic integration, connected to a node on the same mesh.
- It decodes the frame with the same report list (pasted into the blueprint) and fires the event `wican_mesh_telemetry` with `values` and `ages_min`.
- It checks the frame's hash against the pasted list and refuses a frame made from another list ("report list mismatch").
- With a webhook URL set, it posts `{partial: true, autopid_data, status}` to the `wican` integration's own webhook, so the WiCAN's usual sensors update over LoRa too. A value older than the `max_age_min` input (default 15 min, 0 = no limit) is left out of the post (it stays in the event), so an old reading is never shown as current. An integration that knows `partial: true` (a push that carries only some values by design, 2026-12-24) makes a sensor that no frame has carried for its stale time unavailable, or with "Keep last values" on, keeps it marked `stale` with its `last_read` time; older versions keep its last value. `battery.voltage` goes in as `status.batt_voltage`; other dotted names only reach the event.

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

### PKI-only sends (2026-12-10)

While `require_pki` is on (the default) **every unicast we send** (text replies, `mesh.send`, `mesh_link_send`, reports) sets `pki_encrypted` on the ToRadio packet. Meshtastic's router honours it: a node that cannot PKI-encrypt (it has no key for the destination) answers with a routing error instead of falling back to the shared channel key. When the destination is on `allow`, its pinned `key` goes in `public_key` too, and the node refuses when its stored key differs (a NodeInfo that changed the key). A reply or a report therefore never leaves under the channel key, which anyone on the channel holds. A broadcast (to `!ffffffff`) never sets either.

- **A refusal:** a ROUTING packet with error 34 (`PKI_FAILED`), 35 (`PKI_UNKNOWN_PUBKEY`) or 39 (`PKI_SEND_FAIL_PUBLIC_KEY`) counts in `stats.pki_refused` and logs one WARN naming the destination, at most one a minute, **only when all of this holds** (review 2026-12-10; a look-alike is easy to forge: our packet id is in the clear header on the air, and a misaligned serial frame can fake one):
  - it claims to come from our own node;
  - its `request_id` is a PKI-only packet we sent (the id is recorded before the write, and forgotten again if the write fails);
  - that send was at most 5 s ago;
  - its `transport_mechanism` (MeshPacket field 21) is INTERNAL (0 or absent): the node marks what it receives over the air (LORA) and from MQTT (MQTT), and its own locally made NAKs are INTERNAL.

  **What this does not cover:** another client of the same node (a phone paired over Bluetooth, a TCP client). The node forces `from` to itself on a client's packet and leaves its `transport_mechanism` as the client set it (Meshtastic `MeshService::handleToRadio`, checked 2026-12-10), so such a client can forge a refusal that passes. That client already controls the whole node, which is why `node_warnings` flags `bluetooth_on`; keep the node to this one client. A node older than field 21 always reads 0, and then only the id and the 5 s window remain.
  A rejected look-alike is dropped entirely: no counter, no report state change, never a NAK. (A refusal code from another node keeps the old NAK path.)
- **A report** the node refused this way ends there: `reports_failed` +1, no retry (a retry would only repeat the refusal). Other NAKs keep the retry path.
- Turn `require_pki` off to go back to the node's own choice (PKI when it holds the key, channel key otherwise).

### The node's own configuration (2026-12-10)

During the handshake the node also sends its Config, ModuleConfig and DeviceMetadata. mesh_link keeps a few fields (nothing is stored on flash, about 40 B of RAM) and `GET /api/mesh` shows them:

- `node_fw`: the node's firmware version ("" before the first handshake);
- `node_warnings`: words for settings that work against a command link. A section the node did not send is never warned about.

| Word | Meaning |
|---|---|
| `bluetooth_on` | a paired phone controls the node and competes for packets with this client |
| `bluetooth_no_pin` | Bluetooth with no PIN at all |
| `store_forward_server` | the node keeps incoming texts and never passes them to the client |
| `admin_channel` | the legacy admin channel is on |
| `mqtt_on` | the node bridges the mesh to MQTT |
| `wifi_on` | the node's own Wi-Fi is on |
| `power_saving` | the node sleeps and may miss packets and the heartbeat |
| `no_rebroadcast` | informational: role CLIENT_MUTE or rebroadcast NONE, the car node relays nothing |

One INFO line per handshake lists the version and the warnings.

### Recommended node setup

Set on the node (Meshtastic app or CLI) before using it with mesh_link:

- **Bluetooth off.**
- **No Store & Forward server.**
- **No legacy admin channel.**
- **MQTT off.**
- **Wi-Fi off.**
- **Role `CLIENT`** (not `CLIENT_MUTE`: it relays nothing), **rebroadcast `ALL` or `CORE_PORTNUMS_ONLY`.**
- **Back up the node's private key** before a full-erase reflash. A new key pair breaks every peer's pinned key: each `allow` `key` (and the home side's) has to be re-pinned.
- **Lockdown mode:** Meshtastic's lockdown mode (nRF52 builds such as the RAK4631, opt-in with a passphrase) blocks non-admin packets from an unauthenticated client. mesh_link does not support it yet, so leave it off.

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
  - `stats` {frames, decode_errors, synced, desyncs, discarded_bytes, rxq_full, held_voided, held_full, packets, dms, accepted, refused, strangers, unproven, challenges, challenges_limited, challenges_locked, sent, send_errors, handshakes, heartbeats, sessions_lost, reports, report_errors, last_report_bytes, reports_delivered, reports_failed, report_retries, reports_skipped, pki_refused};
  - `node_fw` and `node_warnings` (see "The node's own configuration");
  - `recent` (the last 8 DMs to our node, newest first: `age_s`, `from`, `id`, `pki`, `key`, `cmd`, `verdict`).
- **`POST /api/mesh/send {to, text, ack?}`:** `{ok, id}`. 409 with no node session; 400 for a bad `to` or no text.

## Files

| File | Contents |
|---|---|
| `mesh_link.c` | the task, the session, the gate's glue, sends, status |
| `mesh_link_pb.c` | framing and the minimal protobuf walker (pure) |
| `mesh_link_auth.c` | the gate (pure) |
| `mesh_link_chal.c` | challenge codes for timed commands (pure) |
| `mesh_link_settings.c` | the settings |
| `mesh_link_events.c` | the event source and action, the `mesh` status, the value `mesh.node`, `status.changed {id:mesh}` |
| `mesh_link_http.c` | the HTTP routes |
| `mesh_link_status.c` | the `GET /api/mesh` document, from an engine snapshot |
| `mesh_link_report.c` | the telemetry frame and its report list (pure) |
| `mesh_link_report_send.c` | a frame from live values, its ACK and retries |
| `mesh_link_pb_wire.h` | the protobuf wire reader, shared by the pure decoders |
| `mesh_link_pki.c` | PKI-only rules: which sends pin a key, the allow-key rule, refusal numbers, the sent-id ring, the warning limiter (pure) |
| `mesh_link_nodecfg.c` | the node's Config / ModuleConfig / firmware out of the handshake frames, and the warning words (pure) |
| `mesh_link_migrate.c` | the settings migration v1 to v2 (pure, cJSON only) |
| `mesh_link_node.c` | the engine's state for the two above, and their log lines |
| `mesh_link_port.c` | the USB serial port: `usb_acm_cli`'s claim, the RX queue, the write (2026-12-17) |
| `tools/check_meshtastic_contract.py` | checks the C code's protobuf assumptions against the official `meshtastic` package |
| `tools/wican_mesh_frame.py` | the reference codec of the frame (encode, decode) |
| `ha/wican_mesh_telemetry.yaml` | the Home Assistant blueprint that decodes the frame |
| `examples/` | the scripts `mesh_STATUS/HELP/ECHO/REPORT.be` and the the script `led_status.be` and its rule `rule_led_status.json`, rules `mesh_dispatch`, `mesh_report_offline` (JSON) the user guide uses |

## Memory footprint (estimated)

- **PSRAM:**
  - the 6 KB task stack;
  - the 512 B frame reassembly buffer;
  - the 516 B TX frame;
  - the 24 × 130 B RX queue store;
  - the 4 × 520 B held-DM store;
  - the auth state (16-entry seen ring; per allowed sender 472 B of challenge state (4 pending codes, the last open run, the code history, the gap and lockout counters), 4 senders: the auth state is 2.0 KB by `sizeof` on the x86-64 host build, an estimate for the target, not measured on the device), the decoded frame, the 8-entry recent ring (~0.4 KB);
  - the config (~0.3 KB, twice: applied + validate scratch).
- **Internal:** the TCB, the queue control block, two mutexes.
- **Stack peaks:** `parse_text` (~0.5 KB) and the status JSON.
- **Node configuration and PKI (2026-12-10):** about 40 B for the handshake copy and 40 B for the published one, a sent-id ring with send times (about 136 B), all internal RAM (estimated from the structs, not measured). The 6 KB task stack and the other buffers are unchanged.
- **Heap:** none per packet; cJSON only in the HTTP status.
- **Flash writes:** none (settings are the manager's).

## Tests

Host suite (`host_test/`, 95 tests; unchanged 2026-12-17, `mesh_link_port.c` is glue over `usb_acm_cli`'s claim, tested there; unchanged 2026-12-15, the new code is glue over `event_manager_net_edge()`, tested in event_manager; built with AddressSanitizer + UBSan):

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
  - **challenge codes (2026-12-10):**
    - a 6-digit code per timed word without a time (word upper-cased, leading zeros kept, any 32-bit draw reduced mod 10^6), no wall clock needed, and its exact reply, which is the answer to send back (`LOCK 482193`, `ECHO hello there 482193`, `UNLOCK 000007`; the re-sent code alike), accepted when pasted back;
    - a correct code accepted once, the second use `bad_code`; 120 s still valid, 121 s expired;
    - a bad answer does not spend the pending code (the owner's code still works after a replayed wrong answer);
    - bound to the word and to the args (changed, dropped, added; spacing normalised);
    - never a repeat of the last 16 codes (a clashing draw is re-drawn; a stuck RNG steps up: 40 codes, none equal to the 16 before it);
    - a request while a code is pending re-sends the same code; a different args on the word replaces it only after the 20 s gap;
    - 4 pending codes per sender, one per word: a replayed request for another word re-sends and never replaces, the least recently used goes when full, an expired one first, a flood of other-word requests leaves the owner's code alone;
    - the 20 s reply gap: 100 replayed requests and bad answers inside 20 s give exactly one reply; it is shared by code replies, `bad_code`, the lock notice and the gate's refusals; an accepted answer clears it, a wrong one does not;
    - the lockout: the replay-guess loop (request, wrong answer, repeated) locks after 3, everything is silent while locked (even the right code) except the one notice with its exact sentence and minutes rounded up (10, 2, 1, 20), a new notice per lockout, also with `reply_refusals` off; the other sender is not affected;
    - escalation 10 min, 20 min ... capped at 24 h (14 lockouts, five of them at the cap: the level stays 8 and each stays 86400 s); the level is kept across accepted answers and epoch commands while an attacker keeps guessing, and decays by one per 24 h without a bad answer (also several at once);
    - only exactly 6 digits count toward the lockout (8 wrong-length answers: no lockout), and the changed-args rule (a token on other args, or after a code pending without args, is a new request with those args; exactly 6 digits stays an answer);
    - the epoch form works while locked out; an accepted epoch command ends the lockout (keeping the level), a refused (stale) one does not; open commands run while locked out;
    - refusal replies (`format`, `unknown_cmd`, `no_clock`, `future`) under a flood and mixed with challenge replies: one per 20 s per sender, the other sender independent; a replied refusal's packet repeats as `replay`;
    - one open command per sender per 10 s, whatever the word (another sender independent; a replayed capture 100 times runs once; the limited packet is remembered; trailing digits stay args; independent of the 20 s gap both ways);
    - the token table (1 to 8 digits with and without a pending code, exactly 6, 7, 8, 9 to 12, 13 digits; per word; an expired code is no code pending);
    - **bare code:** accepted for the newest live slot among four live words (spaces trimmed, then the next newest, gap cleared, seen ring first); an OLDER slot's code is a counted `bad_code` while the full `WORD CODE` form still works for it; a re-sent code does not become the newest; a wrong one counted and replied once per 20 s as `CODE refused: bad_code`, three lock; expired is `bad_code`; silent while locked (one notice); never another sender's slot; strangers and unproven senders never reach it; 5-, 7- and 8-digit numbers and `482193 lock` are not answers (an unknown word, never counted; a word when `commands` is empty);
    - **trailing punctuation (2026-12-10):** `.`, `,`, `!`, `?` and spaces at the end of the DM are dropped before tokenising (`LOCK 482193.`, `482193.`, `lock.`, `unlock!`, the epoch form), only at the end: `echo hi. there` and `echo a.b, c` keep theirs, `482.193` is not a code, and a DM of nothing but punctuation is `format`;
    - independent senders; a stranger, `not_pki` and `wrong_key` never get a challenge, a bad-answer count or a gap slot; an unknown word never gets a code;
    - the seen ring applies first (a replayed request or answer is `replay`);
    - the reply rules (`LOCK refused: wrong or old code, ...`, none for stale, replay, before_boot, locked or a gap-limited request, a challenge answered with `reply_refusals` off) and the UTF-8 cut of a reply;
- **node / key parsing;**
- **PKI-only sends (2026-12-10):**
  - the ToRadio packet with `public_key` (16) and `pki_encrypted` (17), byte-exact against the official Python protobufs; without them the existing vectors are unchanged;
  - which sends are PKI (a unicast, with the pinned key; never a broadcast; nothing with `require_pki` off);
  - the exact refusal sentence for an `allow` item with no key while `require_pki` is on, and no refusal with it off;
  - the routing errors that count as a PKI refusal (34, 35, 39, and not 5, 6, 36, 38);
  - the sent-id ring (time, drop, wrap); the one-WARN-a-minute limiter;
  - the refusal predicate: each of the five conditions failing alone rejects (not a refusal error, not our node, unknown id, older than 5 s or a clock gone backwards, any non-INTERNAL transport, a dropped id), all true accepts; `transport_mechanism` decoded from real frames;
  - `report_port` 257 refused with its sentence, 256, 258, 511 accepted;
- **settings migration v1 to v2:** keyless items dropped and keyed kept, `require_pki` absent = on, `require_pki` false keeps keyless, `heartbeat_s` 900 and 601 to 600 and 600 / 300 untouched, a document without the keys, a bad item, the current version untouched, bad input, reserved names (`last`, `!1a2b3c9c`, `1234`) dropped even with `require_pki` off, `report_port` 257 to 256 and 300 untouched;
- **node configuration:**
  - every Config / ModuleConfig section and the firmware version, from frames made by the official Python protobufs;
  - each warning word, and "a section never received is never warned about";
  - the 24-character firmware cap, control bytes, unknown variants and fields, a wrong wire type, a group type, and every truncation of a frame;
- **decoder fuzz:** every frame above, cut at every length and mutated 400 times (bit flips, random bytes, rewritten tags, random lengths, runs of continuation bytes), plus random garbage, through `ml_pb_decode`, `ml_pb_routing_error`, `ml_nodecfg_feed` and `ml_stream_byte`, and mutated Routing payloads (ACK, NAKs, the PKI refusals) on their own through `ml_pb_routing_error`; fixed-seed xorshift, no libc `rand()`. No crash, no read outside the input (exact-size heap copies under AddressSanitizer), every payload pointer inside the input.

Run: `~/wican/hosttest.sh mesh_link <tree>` on the build box.

### The Meshtastic contract check (2026-12-10)

`tools/check_meshtastic_contract.py` imports the official `meshtastic` Python package and asserts, from one table, every field number and wire type, oneof member, enum value, routing error number and stream constant the C code relies on (each row names the C file it backs). It prints the package version and exits 0 when all match, and exits 1 with one `MISMATCH` line per difference.

```
pip install meshtastic==2.7.9      # or: pip install --upgrade meshtastic
python components/mesh_link/tools/check_meshtastic_contract.py
```

Run it when a new Meshtastic release comes out, before trusting the new firmware on the car's node.

## The "mesh" status and the status LED (2026-12-15)

mesh_link registers the status `mesh` ("Meshtastic radio ready"; `${status.mesh}`,
`value('status.mesh')`, listed by `GET /api/events/status`) and the value
`${mesh.node}` (the node, `!1a2b3c9c`, empty when none is known). It is an
add-on: a build without mesh_link has neither. The task announces
`status.changed {id:mesh}` on an edge of ready (session ready, lost, port gone,
stopped; `ml_events_ready()`, once per task lap). One rule and one script drive
the LED from every provider: `examples/rule_led_status.json` runs
`examples/led_status.be` on `status.changed` (Wi-Fi + VPN up: solid green;
Wi-Fi up, VPN down: orange slow blink; Wi-Fi down, a USB device: green slow
blink; Wi-Fi down, none: red fast blink). Keep a separate rule on
`sleep.entering` that runs `led.clear`. `status.changed` is an edge: nothing
shows before the first change after boot (see the comment in the script).
