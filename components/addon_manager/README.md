# addon_manager

## Summary

The runtime add-on engine (2026-12-16). An add-on is a small program in
Berry, installed as a folder on the device's own storage:

```
/data/addons/hello/manifest.json
/data/addons/hello/main.be
```

At boot the engine reads every folder of `/data/addons`, checks each
manifest, and runs every add-on it accepts on its one `addon_run` task:
each in a Berry VM of its own, its main file run once, then its timers'
callbacks one at a time, so a VM is never entered twice. An add-on cannot
take internal RAM, cannot take more PSRAM than its manifest asks for,
cannot hold the CPU, and cannot speak for a component of the firmware.

It is part of the base build and joins the boot as a component pack of
ext_manager (`WICAN_EXTENSION(addon_manager, 1000, ...)`): its init runs in
`ext_manager_init_late()` (after every component's init, before the
settings apply pass), its start in `ext_manager_start_late()` (before
`event_manager_start`), its stop in `ext_manager_stop()` (sleep). main
calls nothing of it. Without a `/data/addons` folder it creates no task.

Phase 2 of the design (Discussion #1135) is the engine core and the
bindings an add-on needs to run on its own. Phase 3 (2026-12-17) lets an
add-on take part the way a component does: it offers **statuses, events,
rule actions, values and settings**, declared in its manifest and
registered at init (below, "What an add-on offers the firmware"). Phase
4 (2026-12-18) enforces the permissions, adds the helpers and the
permissioned bindings, and gives an add-on the USB serial port.
An add-on is installed from one `.wca` package (2026-12-29, "Installing a
package (.wca)" below); uninstalling, and what
happens to the saved settings, is below ("Settings on install and uninstall").

### The manifest

```json
{
  "id": "hello",
  "version": "1.0.0",
  "name": "Hello",
  "main": "main.be",
  "firmware": ">=6.1.0",
  "permissions": [],
  "resources": { "psram_kb": 64, "internal_kb": 0, "cpu": "low" }
}
```

| Key | | What |
|---|---|---|
| `id` | required | 1 to 15 of `a-z`, `0-9`, `_`; the name of its folder. Not the name of a source the firmware declares (`autopid`, `addon`, ...): its events carry it |
| `version` | required | a text of 1 to 15 characters |
| `name` | | 31 characters at most |
| `main` | `main.be` | a file of the folder, ending in `.be`, 96 KB at most |
| `firmware` | | checked when a package is installed: empty, or `>=X.Y.Z` (whole numbers) or `>=X.Y.Z-alfa.N` / `>=X.Y.Z-beta.N` (2026-12-30; below) against the running version; any other form is refused (2026-12-29) |
| `permissions` | `[]` | what it may use beyond the always-allowed bindings (below, "Permissions"); an unknown name refuses the manifest |
| `resources.psram_kb` | 64 | 16 to 1024: the VM's cap |
| `resources.sd_kb` | 1024 | 1 to 65536: the quota of its folder on the card (`sd` permission); above, or not a whole number, refuses the manifest |
| `resources.internal_kb` | 0 | must be 0 |
| `resources.cpu` | `low` | `low`: 50 ms a callback, 5 % of every 10 s; `normal`: 200 ms, 20 % |

| `statuses` | `[]` | up to 4 `{id, label}`; below |
| `events` | `[]` | up to 8 names; below |
| `actions` | `[]` | up to 4 `{name, label}`; below |
| `values` | `[]` | up to 16 `{name, unit}`; below |
| `settings` | `[]` | up to 24 `{key, type, default, min, max, max_len, label, filter}`; below |

Other keys are skipped, so a newer manifest loads. A refused manifest
leaves the add-on `invalid` with one sentence saying why (GET
`/api/addons`, and a W line).

### Permissions

**Default deny.** A VM gets the always-allowed bindings (below, "The
bindings") and only the ones its manifest's `permissions` grant: a binding
that is not granted is not registered at all, so calling it raises (Berry
calls `nil`). There is no prompt at run time.

| Name | Grants |
|---|---|
| `serial` | the `serial` binding, any USB serial device |
| `serial:VID:PID` | the `serial` binding, this device only (1 to 4 hex digits each, `serial:10c4:ea60`); up to 4 of them |
| `values.read` | `value(name)` and `value_age(name)`: every value a template can name, the car's position included |
| `store` | `store`: a small key/value file of the add-on's own |
| `logger` | `logger.write(name, n)`: a number into the data logger's params stream as `<id>.<name>` |
| `sd` | `sd`: files in its own folder `/sd/addons/<id>/` on the SD card |
| `ble.state` | the `ble` module: `ble.state()` and `ble.on_state(fn)`, the Bluetooth link state (2026-12-28, "Bluetooth" below) |
| `ble.scan` | the `ble` module with `ble.scan()` and `ble.scan_stop()`: one passive scan; includes `ble.state` |
| `ble.connect` | the `ble` module with `ble.connect()`, `ble.read()`, `ble.write()`, `ble.subscribe()`, `ble.unsubscribe()`, `ble.services()` (2026-12-31), `ble.disconnect()`, `ble.connected()` and `ble.on_disconnect()`: one Bluetooth LE link to a device, no pairing; includes `ble.state` (2026-12-30, "Connecting" below) |
| `ble.connect:picked` | the same calls as `ble.connect`, but only to the devices picked in the add-on's own `ble_device` settings (2026-12-31, "The device picker" below). The manifest must have such a setting. A plain `ble.connect` covers it in an update, not the reverse |
| `publish` | `publish(name, value[, unit[, ttl_s]])` and `unpublish(name)`: a number into the car-value table (the HA push, MQTT, the logger, the dashboard, rules), shared with scripts' `setvalue()` (0 to 64 names together, default 18, the autopid setting `script_values_max`); it expires after `ttl_s` (300 by default) and is removed when the add-on stops |
| `usb.info` | the `usb` module with `usb.devices()`: what is attached to the USB port (IDs, classes, names, interfaces, endpoints, the WiCAN driver of each); read only, opens nothing (2026-12-31, "Discovery" below) |
| `events.read` | reserved: accepted, no binding yet |
| `secrets` | reserved: accepted, no binding yet |

An unknown name (`permission "events" is not known`, `permission "ble.x" is not known`), a name longer than
31 characters, or a fifth `serial:VID:PID` refuses the manifest: a typo
fails closed, never silently open. A name given twice is granted once.
`GET /api/addons` shows each add-on's granted set as `permissions`, in
the manifest's spelling (hex in lower case). No permission reaches a car
action, a rule action, another add-on's VM or data, or a file outside the
add-on's folder.

### What an add-on offers the firmware (the hooks)

```json
{
  "id": "demo",
  "statuses": [ { "id": "demo_ready", "label": "Demo ready" } ],
  "events":   [ "tick", "button" ],
  "actions":  [ { "name": "ping", "label": "Ping the demo" } ],
  "values":   [ { "name": "count", "unit": "" } ],
  "settings": [ { "key": "interval_s", "type": "int", "default": 10,
                  "min": 1, "max": 3600, "label": "Interval" } ]
}
```

| Key | Registered as | Rules |
|---|---|---|
| `statuses` | `event_manager_register_status(id, label, ...)`: `${status.demo_ready}` in a rule's `when` or a template, `status.changed {id, ready}`, the Status LED's table | `id` is the add-on's id, or its id, `_` and more (15 characters of `a-z 0-9 _` at most); `label` 31 characters at most (the id when left out). Starts false |
| `events` | the source `<id>` with these names: a rule matches `on: "demo.tick"` | each 1 to 15 of `a-z 0-9 _`. `emit()` of a name not declared is still published (the event log shows it) but no rule can match it: one W line a run says so |
| `actions` | the action `<id>.<name>` (`demo.ping`; event_manager's names are `<owner>.<verb>`) | `name` 1 to 15 of `a-z 0-9 _`, `label` 31 characters at most. Not undoable, not for a rule that runs asleep |
| `values` | one prefix reader `<id>.` for all of them: `${demo.count}` | `name` 1 to 15 of `a-z 0-9 _`, `unit` 7 characters at most. Missing (not found) until `set_value()` |
| `settings` | the settings descriptor `addon_<id>`: `GET`/`PUT /api/settings/addon_demo`, its `/schema`, the settings page | `type` `int` (whole numbers, `min`/`max` optional, not both 0: settings_field_t reads that as no bounds), `bool`, `string` (`max_len` 1 to 600, 63 when left out) or `ble_device` (2026-12-31, a Bluetooth address picked on the settings page: a text of 24 at most with an optional `filter`; "The device picker" below); `default` checked against them (0, false or "" when left out, an int's moved into its `min`/`max`). A string's text takes `max_len` + 1 bytes of PSRAM, allocated at init for that add-on only; its defaults share 1,022 characters in the manifest's slot. All of them together must fit one save (the settings page sends the whole object, and a `PUT` body is 8 KB at most): their JSON at worst, a text's every byte escaped as two and an int as long as `-2147483648`, is 7,168 bytes at most (api_http's `API_PUT_BODY_MAX` of 8,192 less 1 KB to spare), else the manifest is refused (`settings: a save can take N bytes, more than 7168`); five strings of 600 fit, six do not. The budget assumes escapes of 2 bytes: a text of other control characters (6 bytes each, `\u0001`) or a client that escapes non-ASCII as `\uXXXX` can still pass it, so the add-on settings page must count a field in UTF-8 bytes and refuse control characters, and settings_manager's own validation of the `PUT` is the final guard. `real` and a `list` of texts are refused: settings_field_t has neither yet. The `label` is kept but not shown: settings_field_t has no label, so the page shows the key |

Each list's items must have different names. **An add-on registers whole
or not at all**: before it registers anything the engine checks
- that its id and its status ids are no name of the firmware's
  (`event_manager_name_used()`: a source of that name, an action or a value
  that is it or begins with `<name>.`, a status with that id):
  `the id autopid is taken by the firmware`, `status wifi_x is taken by the
  firmware`;
- that each registry has room for all of it (`event_manager_room()`,
  `settings_manager_capacity()`, and the engine's own totals below):
  `statuses: the firmware has room for 3 more, this asks for 4`.

Either refusal leaves it `invalid` with that sentence and nothing of it
registered. The registries are init-time: a script cannot add a status
or an action at run time, it drives what its manifest declared.

**The engine's totals**, all add-ons together: 8 statuses, 16 actions, 8
value readers (one an add-on) and 8 declared events. A status reader and
an action's run take no context argument in event_manager's API, so each
takes one of a fixed set of trampolines (`addon_tramp.c`: `st0..st7`,
`act0..act15`; a `void *ctx` upstream would remove them); and the
registries are shared with the firmware (40 sources, 40 actions, 24
values, 16 statuses): add-ons register after every component (see the
start of this README), and the totals keep what is left from going to
add-ons alone. Measured on this base (2026-12-17, the WiCAN PRO build):
the firmware registers 30 sources, 15 actions, 9 values and 8 statuses, so
the room is 10, 9, 15 and 8; the engine's totals are the smaller number
for each but statuses, where both are 8.

### The bindings

| Binding | What |
|---|---|
| `log(...)`, `print(...)` | one I line, `<id>: <the values>`. 2026-12-30: a `tostring()` of the add-on that calls `log()` again (from `log()` converting an argument) writes its own line, cut at 80 characters and marked `(nested)`; one nested deeper is dropped and counted on the next outer line (`(N nested log calls dropped)`), so the outer line stays whole |
| `millis()` | ms since boot |
| `every(ms, fn)` → id | `fn()` every `ms` (100 ms to a day) |
| `after(ms, fn)` → id | `fn()` once, `ms` from now (0 to a day) |
| `cancel(id)` → bool | stops a timer of the add-on's own |
| `emit(name [, {key: value}])` → bool | publishes an event whose source is the add-on's id, whatever it asks for; `name` 1 to 15 of `a-z 0-9 _ .`; up to 6 values (numbers, bools, texts of 47 characters); 10 events a second, bursts of 20 (past that the event is dropped and counted, never queued, so the firmware's own events keep their place); false while the event manager does not run (the main file runs before it starts) |
| `set_status(id, on)` → bool | sets a status of its manifest; the LED and rules see it within half a second (`event_manager_status_changed()`). false and a W line for an id its manifest does not declare |
| `on_action(name, fn)` | `fn(args)` runs when a rule runs `<id>.<name>`; `args` is a map of the rule's rendered `with` (texts of 255 bytes at most each and 512 together, cut at a character boundary; numbers, bools; a template such as `"${n}"` arrives as a text, `int(args["n"])`; lists, objects and null are left out; 8 keys at most). One handler an action: a second call replaces it. A name its manifest does not declare raises `value_error` |
| `set_value(name, v)` → bool | sets a value of its manifest (a finite number, a bool, a text of 47 characters at most): readers see it at once. false and a W line when undeclared or of another type |
| `clear_value(name)` → bool | the value goes missing (a template or `when` sees it as not found) |
| `settings()` → map | its saved settings, the defaults filled in (a change is applied at the next boot, as every setting of the firmware's; settings_manager has no live hook) |

Not `status`, `set` and `clear`: a global the add-on assigns
(`status = 1`) replaces the binding of that name, and `set` and `clear`
say nothing of what they set. The W lines of these bindings are 10 a run
at most.

Each add-on has 16 timers at most (128 in all: 8 add-ons never run
short). Event keys are kept for good (event_manager keeps the pointer);
each add-on brings 16 new keys at most.

Berry's own modules are there (`string`, `math`, `json`, `gc`, ...)
except four, which `import` answers with nil: `introspect` (with
`bytes()` it reads and writes any address), `global` (the engine's own
globals), `debug` and `solidify` (they write through the console port
script_engine captures). Files are not there either (`be_fopen` opens
nothing).

Every add-on VM is **sandboxed**: Berry's `sandboxed` VM flag, set by the
engine, keeps an add-on inside its own memory. Scripts' VMs are not
sandboxed. `bytes` keeps its buffer's address and size in members named
`.p`, `.len` and `.size`. Before the sandbox, an add-on could change them
and so read and write outside the buffer. In a sandboxed VM:
- a member whose name starts with `.` cannot be read, set or called
  (`obj.(".len")` raises `attribute_error`), and no `member`/`setmember`
  method of a class is asked for one;
- a `bytes` method called on something that is not a `bytes` (or a
  subclass) raises `type_error`;
- `bytes` neither gives out nor accepts a raw address: `_buffer()`,
  `_change_buffer()`, a mapped `bytes(address, size)` and a second
  `init()` on the same object raise `type_error`;
- no add-on code runs while a `bytes` method holds its buffer's address:
  - the endianness argument of `getfloat`/`setfloat`/`addfloat` is read
    as true or false, and an object there raises `type_error`;
  - only the builtin `range` can slice;
  - the garbage collector runs only `bytes`' own destructor, which frees
    the buffer. An add-on's `deinit()` methods, and native functions
    stored as one, never run.

They do not run when the engine deletes the VM either: there they would
run outside the protected call and without a deadline. Instead the engine
frees the buffers of the add-on's `bytes()` objects in C just before it
deletes the VM. (Before this fix, these buffers leaked at every stop.)

An add-on's events can be seen in `GET /api/events/log`. A rule matches
declared events only: the manifest's `events`.

### The helpers (always allowed)

| Binding | What |
|---|---|
| `random_u32()` → int | 32 bits of the hardware RNG (`esp_random()`: a CSPRNG while the radio is on, which it always is on a WiCAN). Berry's `math.rand` is libc `rand()`: predictable, never for codes or nonces |
| `random_bytes(n)` → bytes | `n` from 0 to 256 bytes of the same; else `value_error` |
| `clock()` → `{epoch, valid}` | the wall clock in seconds, and whether it was set from a trusted source this boot (`rtc_manager_time_valid()`); Berry's `time.time()` cannot say that |
| `memory()` → map | the heap, in bytes: `internal_free`, `internal_min_free`, `internal_largest` (the largest free block), `psram_free`, `psram_min_free` (`heap_caps_*` with `MALLOC_CAP_INTERNAL` and `MALLOC_CAP_SPIRAM`; a read, cheap) |
| `crc(kind, data [, init])` → int | `ccitt16` (poly 0x1021, init 0xFFFF), `modbus16` (Modbus RTU), `crc32` (IEEE); `data` bytes or a text, 4 KB at most (else `value_error`). `init` carries a CRC on: `crc(k, b, crc(k, a))` is the CRC of `a` then `b`; it is 0 to 0xFFFF (0xFFFFFFFF for crc32), else `value_error` |
| `sha256(data)` → bytes | 32 bytes, through PSA (as `ota_manager` does); 4 KB a call |
| `hmac_sha256(key, data)` → bytes | RFC 2104 over the same hash (no PSA key store, so nothing is allocated); the key wiped from the stack after |
| `ct_equal(a, b)` → bool | the same bytes, in a time that depends on the lengths only (different lengths: false) |
| `audit(what [, detail])` → bool | a record in the security log's `addon` class: who is the add-on's id (never what it says), detail `<what>: <detail>` cut to 31 characters. One per 10 s per add-on: past that false, counted in `audits_dropped` (`GET /api/addons`); a repeat folds into its record as security_log does |
| `load(file)` → its value | runs `file` of the add-on's **own** folder in its VM (its globals become the add-on's) and hands back the file's value. `file` is 1 to 31 of `A-Z a-z 0-9 _ - .` ending in `.be`: no `/`, no `..`, nothing absolute (else `value_error`). Every file loaded counts against the main file's 96 KB, the main file included, per run (past it `value_error`); a missing file is an `io_error`. The read's wait is not charged to the callback (below) |
| `wire` | the protobuf wire format (below) |
| `crypto` | MD5, SHA-256, HMAC, HKDF, AES-CBC/ECB/CTR, `random()`, ECDH on secp160r1, secp256r1 and x25519 over mbedTLS (2026-12-31, "The `crypto` module" below): pure computation over the bytes handed in, reads no device or user data, so no permission, registered for every add-on like `millis()` and `wire` |

No AEAD or Ed25519: no add-on in view needs them. The standard primitives of a
Bluetooth session (hashes, AES, ECDH) are the `crypto` module below; add-ons
must not build their own.

**`wire`**, for protobuf and similar TLV data (a radio's frames, a BLE
advertisement). The readers never raise on bad bytes, only on arguments
of the wrong kind: a frame from a radio is not trusted.

| Call | What |
|---|---|
| `wire.fields(b [, off, len])` → list or nil | the fields of the message in `b[off .. off+len)` (the whole of `b` by default), each `[field, wt, value]`: wt 0, 1 and 5 an int; wt 2 `[off, len]` into `b` (nothing copied; a nested message is `wire.fields(b, off, len)`). 64 fields a call at most. nil for a varint or field cut short, a length past the end, field 0 or past 2^29 - 1, wire types 3 and 4 (groups), 6 and 7, a range outside `b`, more than 64 fields |
| `wire.varint(b, off)` → `[value, next_off]` or nil | one varint, 10 bytes at most |
| `wire.put_varint(b, v)` → b | appends `v` (a negative int takes 10 bytes, as protobuf writes an int64) |
| `wire.put_tag(b, field, wt)` → b | field 1 to 2^29 - 1, wt 0, 1, 2 or 5 (else `value_error`) |
| `wire.put_fixed32(b, v)` → b | 4 bytes, little endian |

### The `crypto` module (2026-12-31)

Always allowed, **no permission**: pure computation over the bytes an
add-on hands in. It reads no device or user data, keeps nothing between
calls, opens no key store and talks to nothing, so there is nothing to
grant (the same as `millis()`, `sha256()` and `wire`). It is the standard
crypto a modern Bluetooth device wants (an AES-CBC session over an ECDH key
exchange, as the EcoFlow Delta 3 Plus does), over ESP-IDF's mbedTLS 4.1.
`addon_bind_crypto.c` is the binding, `addon_crypto_core.c` the hashes, HMAC,
HKDF, AES and the argument rules, `addon_crypto_ecdh.c` the key exchange (the
pure parts; host-tested with known answers). The module is a global like
`wire`: use `crypto.md5(...)`; `import crypto` is an `import_error`, as for the
other modules of the engine.

Arguments are bytes or texts, results are bytes. At most 4096 bytes of input
a call (else `value_error`). An add-on's own wrong argument is a `value_error`
(or `type_error`) with a sentence naming the field and the range; what a
**device** sends (padding, a peer key) is never an error, it is `nil` and
`crypto.error()` says why, so a device's garbage does not stop the add-on.

| Call | What |
|---|---|
| `crypto.md5(data)` → bytes(16) | RFC 1321 (for protocols that ask for it, not for security) |
| `crypto.sha256(data)` → bytes(32) | FIPS 180 |
| `crypto.hmac_sha256(key, data)` → bytes(32) | RFC 2104 / 4231 |
| `crypto.hkdf_sha256(ikm, salt, info, len)` → bytes(len) | RFC 5869; `salt` and `info` may be `nil` or empty (an empty salt is 32 zero bytes); `len` 1 to 255, else `value_error: crypto.hkdf_sha256: len is 1 to 255` |
| `crypto.aes_cbc_encrypt(key, iv, data [, pad])` → bytes | AES-128 or AES-256 (key 16 or 32 bytes, else `value_error: crypto.aes_cbc_encrypt: key is 16 or 32 bytes`), iv 16 bytes (`... iv is 16 bytes`). `pad` is true by default: PKCS7, the output is `(len / 16 + 1) * 16` bytes. With `pad` false `data` must be a multiple of 16 bytes, else `value_error: crypto.aes_cbc_encrypt: data is a multiple of 16 bytes without pad` |
| `crypto.aes_cbc_decrypt(key, iv, data [, pad])` → bytes or nil | the same; with `pad` the padding is checked and cut. **Bad padding, or data that is not whole blocks (or empty), is `nil`**, error text `bad padding`. Without `pad` the data must be whole blocks (`value_error`) |
| `crypto.aes_ecb_encrypt(key, block)` / `crypto.aes_ecb_decrypt(key, block)` → bytes(16) | one block, for protocols that build their own modes (`block is 16 bytes`) |
| `crypto.aes_ctr(key, nonce, data)` → bytes | the 16-byte `nonce` is the whole counter block and counts up as one big-endian number (NIST SP 800-38A F.5); same call both ways (`nonce is 16 bytes`) |
| `crypto.random(n)` → bytes | `n` 1 to 256 (else `value_error: crypto.random: n is 1 to 256`), from `esp_fill_random` (a CSPRNG while the radio is on) |
| `crypto.ecdh_keypair(curve)` → `{"priv": bytes, "pub": bytes}` | a new key pair; `curve` is `"secp160r1"`, `"secp256r1"` or `"x25519"` (else `value_error: crypto.ecdh_keypair: curve is secp160r1, secp256r1 or x25519`) |
| `crypto.ecdh_shared(curve, priv, peer_pub)` → bytes or nil | the shared secret: the **X coordinate**, big endian, a field wide (20 bytes for secp160r1, 32 for secp256r1, and for x25519 the 32-byte `u` of RFC 7748). A `priv` of the wrong size is `value_error: crypto.ecdh_shared: priv is 21 bytes for secp160r1` (32 for the other two); one that is 0 or not below the curve's order is `value_error: crypto.ecdh_shared: priv is not a valid key for <curve>` |
| `crypto.error()` → text or nil | why the last `aes_cbc_decrypt` or `ecdh_shared` gave `nil`: `bad padding`, `peer key has the wrong length`, `peer key is not on the curve`, `peer key is a low-order point`; `nil` when that call worked (the reason is kept in the add-on's own module, so add-ons never see each other's) |

**Keys on the wire.** A `pub` is the raw `X||Y`, big endian, with no `0x04`
prefix: 40 bytes for secp160r1, 64 for secp256r1 (what python-ecdsa's
`to_string()` gives). `peer_pub` takes that, or `0x04||X||Y` (41 and 65
bytes). A secp160r1 `priv` is 21 bytes (its order has 161 bits; python-ecdsa's
`to_string()` of a signing key). x25519 keys are the 32-byte strings of RFC
7748 (little endian); a private key is clamped on use. A peer key that is not
on the curve, or has a length no form has, is `nil` with its reason. For
x25519 a point of small order (mbedTLS refuses the known ones, and a secret
that came out all zero is refused too) is `nil`,
`peer key is a low-order point`. The shared secret is never hashed: the
protocol does that (the EcoFlow way: `key = secret[0..15]`, `iv =
crypto.md5(secret)`, `crypto.aes_cbc_encrypt(key, iv, text)`).

**secp160r1 is not an mbedTLS curve.** Its parameters are loaded into an
`mbedtls_ecp_group` by hand (`addon_crypto_ecdh.c`), from SEC 2 v1.0 section
2.2.1: `p = 2^160 - 2^31 - 1` (`ffffffffffffffffffffffffffffffff7fffffff`),
`a = p - 3` (mbedTLS keeps `a = -3` as "A not set"), `b =
1c97befc54bd7a8b65acf89f81d4d4adc565fa45`, `G = (4a96b5688ef573284664698968c38bb913cbfc82,
23a628553168947d59dcc912042351377ac5fb32)`, `n =
0100000000000000000001f4c8f927aed3ca752257` (161 bits), `h = 1`. The digits
were checked one by one against two independent copies: python-ecdsa 0.19.2's
`ecdsa.curves.SECP160r1` and OpenSSL 3.5's explicit parameters
(`openssl ecparam -name secp160r1 -param_enc explicit`); SEC 2's own text was
not re-read. The host tests then check the arithmetic with the curve: two
key pairs and their shared secret from python-ecdsa (both ways), a private
key of `n - 1` whose public key must be `G` with `Y` negated, `n` and 0 as
refused private keys, and points off the curve. The group's `id` stays `NONE`,
and the stock `mbedtls_ecp_mul`, `mbedtls_ecp_check_pubkey` and
`mbedtls_ecp_gen_privkey` work on it unchanged (they only read the group's
numbers); there is no fast reduction for this prime, so it is slower than the
curves mbedTLS knows (below).

**What the build needs.** `MBEDTLS_ECP_C` with the short Weierstrass code and
the Curve25519 and secp256r1 groups, `MBEDTLS_AES_C` with CBC and CTR, and
PSA's MD5 and SHA-256. The firmware's `sdkconfig` (checked 2026-12-31):
`CONFIG_MBEDTLS_ECP_C=y`, `CONFIG_MBEDTLS_ECP_DP_SECP256R1_ENABLED=y`,
`CONFIG_MBEDTLS_ECP_DP_CURVE25519_ENABLED=y`, `CONFIG_MBEDTLS_ECDH_C=y`,
`CONFIG_MBEDTLS_AES_C=y`, `CONFIG_MBEDTLS_CIPHER_MODE_CBC=y` and `_CTR=y`,
`CONFIG_MBEDTLS_MD5_C=y` with `CONFIG_MBEDTLS_ROM_MD5=y`. With the ROM MD5 the
legacy `mbedtls_md5_*` functions are not built, so MD5 and SHA-256 go
through PSA (`psa_hash_*`, as `sha256()` does); AES and ECP use mbedTLS 4.1's
`mbedtls/private/` API (`aes.h`, `ecp.h`, `bignum.h`; the PSA API has no
secp160r1). No change to the sdkconfig.

**Memory.** mbedTLS allocates inside each call and frees before it returns:
`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y` in `wican-fw/sdkconfig`, so those
allocations (the key exchange's numbers and tables, about 2 to 6 KB) go to
PSRAM, not internal RAM; they are not charged to the add-on's cap (they are
gone when the call ends). An AES call's output is built in a Berry buffer
(charged to the add-on, wiped before it is dropped), never in a static
buffer or on the 16 KB task stack; the C-side buffers that held a key, a
secret or plain text are wiped with `mbedtls_platform_zeroize` before a call
returns, and every mbedTLS context is freed on every path.

**CPU time: use `cpu: normal`, and expect a key exchange to be close to its
limit.** An ECDH call cannot be cut short. Measured 2026-12-31 on the build
box (Xeon E5-2630 v4, x86-64, gcc -O2, no sanitizers, a new group each call,
mean of 100): secp160r1 3.9 ms for a key pair and 3.2 ms for a shared
secret; secp256r1 0.53 and 1.5 ms; x25519 1.3 and 1.4 ms (under the host
suite's sanitizers, 2 to 3 times that). **Estimated, not measured on a
device**: the ESP32-S3 at 240 MHz runs the same bignum code with 32-bit
limbs and no assembler, about 7 to 12 times the host's cycles: roughly 110
to 190 ms for a secp256r1 or x25519 shared secret (secp256r1 key pair 40 to
65 ms, x25519 key pair about the same as its shared secret), and 230 to 490
ms for secp160r1 (the generic reduction makes it the slowest of the three).
**The key exchange's time is credited (2026-12-31, `addon_vm_compute()` in
`addon_vm.c`, declared in `addon_vm_credit.h`):** `ecdh_keypair` and
`ecdh_shared` measure themselves and their time is taken out of the call's
limit, from the same 500 ms a call as the I/O credit, so a stop's 3 s wait
still holds. A call of the `normal` class (200 ms) may then run up to about
700 ms when the rest is a key exchange; `low` (50 ms) about 550 ms. The 10 s
CPU budget is still charged in full: one secp160r1 handshake (about 0.5 s
for a key pair and a shared secret, estimated) fits `normal`'s 2 s a window,
a loop of them is stopped there. Use `cpu: normal` for an add-on that does
key exchanges, and measure on the car before relying on the estimate (the
hashes, HMAC, HKDF and AES of 4 KB take well under a millisecond on the host,
a few ms at most on the device). `random()` is a few microseconds.

| Not in the module | Why |
|---|---|
| AEAD (GCM, ChaCha20-Poly1305), Ed25519, RSA, ECDSA | no add-on in view needs them; add-ons build GCM-like modes from `aes_ecb_*` or `aes_ctr` if a protocol requires |
| SHA-1, SHA-512, a streaming hash | add on request |
| the shared secret's derivation | the protocol's own business (`hkdf_sha256`, `md5`, a cut) |

The PC harness builds the module against mbedTLS 4 from ESP-IDF's tree
(`IDF_PATH`, or `-DMBEDTLS_DIR=<tf-psa-crypto>`): it compiles the same three
files with a stand-in only for PSA's hashes. Without mbedTLS the module is
off there and `harness.has_crypto()` is false.

### The permissioned bindings

Registered only when the manifest grants their permission (above).

| Binding | Permission | What |
|---|---|---|
| `value(name)` → number, text or nil | `values.read` | what a template reads for `${name}` (`event_manager_value_read()`: the provider's cache, never another VM): a whole number that fits 64 bits as an int, another number as a real, anything else as a text (95 bytes at most); nil when missing or unknown. **Another add-on's values are nil** (`<other id>.…`): no add-on reads another's values, settings, store or VM. Its own are readable |
| `value_age(name)` → seconds or nil | `values.read` | the value's age when its provider says (an age reader, as a rule's `fresh_s` uses), else nil |
| `store.get(k)` → value or nil | `store` | its own key/value store |
| `store.set(k, v)` → bool | `store` | `v` an int, a real, a bool or a text of 255 bytes at most (no control character but tab, newline and carriage return); `k` 1 to 31 of `A-Z a-z 0-9 _ - . :`. false and a W line when the text would pass 4 KB, past 64 keys, or a bad key or text |
| `store.remove(k)` → bool | `store` | true when it was there |
| `store.keys()` → list | `store` | its keys, oldest set first |

**The store** is `/data/addons/<id>/kv.json`, a JSON object, read when
the add-on starts (a file that is not a store of 4 KB at most: it starts
empty, the file left as it is until the add-on sets something) and kept
as its canonical text in 4 KB of PSRAM while it runs. A change is
written (atomically, through `filesystem_write`) by `addon_run` between
callbacks, at most once per 60 s with the changes in between coalesced
(10 s until 2026-12-30; a set that leaves the text as it was is no
change), and at once when the add-on stops (a crash, sleep). A write that
fails is tried again 60 s later; one that fails at the stop loses that
change. Before a planned restart (2026-12-31) a pre-restart hook
(`addon_kv_sync.c`) has `addon_run` write every changed store at once and
waits for it, a second at most, so a restart does not lose the last minute.

**`logger` and `sd` (2026-12-18).** Two permissions, and `memory()` above
(always allowed).

| Binding | Permission | What |
|---|---|---|
| `logger.write(name, n)` → bool | `logger` | one number as `<id>.<name>` in the data logger's params stream (`memwatch.heap_free`). `name` 1 to 31 of `a-z 0-9 _` (else `value_error`); `n` an int or a real (a bool or a text raises `type_error`). 16 distinct names per add-on and 20 writes per 10 s window; past either, false |
| `logger.error()` → text or nil | `logger` | why the last write was refused: `no_logger` (no sink wired), `names` (a 17th name), `rate`, `refused` (the logger did not take it: it is off, or its name table is full, or the value is not finite) |
| `sd.append(name, data)` → bool | `sd` | adds `data` (a text or bytes, 16384 bytes at most) to the end of the file; creates it |
| `sd.write(name, data)` → bool | `sd` | replaces the whole file atomically (`filesystem_write`: `<name>.tmp`, fsync, rename) |
| `sd.read(name [, offset [, len]])` → bytes or nil | `sd` | `len` defaults to and is cut at 16384; past the end: empty bytes |
| `sd.size(name)` → int or nil, `sd.remove(name)` → bool | `sd` | |
| `sd.list()` → `[{name, size}]` or nil | `sd` | up to 32 files; an empty list when the folder does not exist yet |
| `sd.free()` → int or nil | `sd` | bytes left of its quota |
| `sd.error()` → text or nil | `sd` | why the last call failed (nil after one that worked): `no_card`, `name`, `quota`, `too_big`, `files`, `card_full`, `not_found`, `io` |

The logger is behind a sink the composition root installs
(`addon_manager_set_logger_sink()`; the firmware's `main_glue_logger.c`
registers each (source, name) once and calls `data_logger_write()`), so
this component does not depend on `data_logger`, and no setting is added:
the logger's own on/off decides whether a row is kept. A refused write
counts in `logger_dropped` of the add-on's entry in `GET /api/addons`. The
name table and the rate window (`addon_logger_core.c`, pure) live from
boot: a restart of the add-on does not clear them.

`sd` gives an add-on one folder, `/sd/addons/<id>/`, made on the first
write; nothing outside it is reachable. A name is 1 to 31 of `A-Z a-z 0-9
. _ -`, not starting with `.` and not ending in `.tmp` (the atomic
write's temp file): no `/`, so no traversal. The quota is the manifest's
`sd_kb` (default 1024, 1 to 65536), at most 32 files, 16384 bytes a call
(`too_big`). The folder is counted by listing it on the add-on's first use
after each start (a temp file a cut power left is removed then), then
tracked. A write is refused (`card_full`) while the card has under 64 MB
free (the free space is read at most every 30 s), so an add-on never
crowds out the data logger or the tx log. Every call opens, works and
closes: no handle lives across calls, so a removed card or a clock step
cannot leave a file open; no card gives `no_card`. The card is not flash,
so plain stdio on `/sd` is right even from `addon_run`'s PSRAM stack
(`filesystem.h`: an `/sd` call needs no internal stack). The time a call
took is credited with `addon_vm_io()` (500 ms a call at most), so a slow
card does not trip the CPU limit.

**Publishing a value** (`publish`, 2026-12-29; `addon_bind_publish.c`, the
rules in `addon_publish_core.c`, pure). An add-on with the `publish`
permission can put a number into the table AutoPID's polled parameters and
scripts' `setvalue()` values live in (`autopid_set_script_value()`), so it
reaches the HA push, MQTT, the data logger, the dashboard and the
`autopid.param` events and rules. Without the permission the two bindings
do not exist. No manifest declaration is needed.

- `publish(name, value[, unit[, ttl_s]])` → bool. `name`: 1 to 31 of
  `A-Z a-z 0-9 _` (AutoPID judges it). `value`: an int or a real (NaN and
  inf are refused). `unit`: a text of 7 characters at most, or nil.
  `ttl_s`: 1 to 86400, 300 by default; 0 is refused here, since an add-on's
  value must expire. A `ttl_s` that is not a whole number or out of range
  raises `value_error`: `ttl_s must be 1 to 86400 (seconds until the value
  is gone)`. Wrong types raise `type_error`: `publish(name, value[, unit[,
  ttl_s]])`.
- It answers true on success. False logs one `addon_warn` line (10 a run,
  with the other notes): `publish <name>: the name must be 1 to 31 of A-Z,
  a-z, 0-9 and _ (or the value is not a number)`, `publish <name>: that
  name is an AutoPID parameter or a value of the firmware`, or `publish
  <name>: the shared value limit is reached (setting script_values_max,
  section autopid)`.
- Rate: 10 calls a second per add-on, bursts of 20 (the token bucket
  `emit()` uses), `publish` and `unpublish` together. Past it the call
  answers false and is counted. The first time an add-on goes over, one W
  line says so, then at most one a minute, with the calls dropped since the
  last line: `publish: 37 calls over the rate (10 a second) dropped` (or
  `unpublish: ...` when an unpublish call was the one dropped). This line
  does not go through `addon_warn`: it is already limited to one a minute,
  and the 10-a-run budget of the other notes would drop it and lose its
  count (2026-12-29, review).
- `unpublish(name)` → bool: the value goes now; false when it is not a live
  value. It only clears a name in this add-on's own list (what it has
  published, see below); any other name is refused with the W line
  `unpublish <name>: not published by this add-on` and false (an add-on
  cannot clear a script's value or another add-on's). That line has its own
  limit, one a minute per add-on, outside `addon_warn`'s budget; the
  refusals held back are counted into the next line: `unpublish <name>: not
  published by this add-on (4 more since the last line)`.

Ownership: the names are one pool shared with scripts (owner SCRIPT), as
many as the autopid setting `script_values_max` allows (default 18, at
most 64). The slot keeps the names an add-on published (up to 64, PSRAM, made at the
first call); when it stops, crashes or is disabled, `addon_run` clears each
with `autopid_clear_addon_value()` (so HA sees them unavailable at once,
not after the TTL) and frees the list. A name a script or another add-on has
meanwhile set again belongs to the last setter and is left alone (since
2026-12-30; before, it was cleared too). If more than 18 different names pass
through one run, a full list first drops the names that are no longer in the
table (expired by their TTL, or cleared by a script: asked with
`autopid_get_value()`); only when none is gone does the oldest leave the
list. 2026-12-30: that live name is cleared in the table at once (before, its
value sat there until its TTL, up to a day, and the add-on's `unpublish()` of
it was refused as not its own). `unpublish()`, the drop and the stop all go
through `autopid_clear_addon_value(addon_id, name)`, which clears only the
add-on's own value.

**The serial port** (`serial` or `serial:VID:PID`; `addon_serial.c`,
`addon_bind_serial.c`), taken through usb_acm_cli's claim (its README),
one add-on at a time:

| Binding | What |
|---|---|
| `serial.open([opts])` → port or nil | `opts`: `vid` and `pid` (a filter, both or neither, within the permission), `baud` 115200 (300 to 4,000,000), `bits` 8, `parity` `"n"` (`n o e m s`), `stop` 1 (1, 2, 15 for 1.5), `dtr` true, `rts` true (set in one request), `idle_ms` 0 (the quiet that marks a gap; 0: none, 60000 at most). nil and `serial.error()` says why: `no_device`, `owned:<owner>` (`owned:addon:<id>` for an add-on), `console_on` (the ESPNetLink console switch is on), `not_permitted` (the device or the filter is outside the permission), `filter`, `no_memory`, `line` |
| `serial.error()` → text or nil | why this add-on's last `open()` or `write()` failed |
| `serial.info()` → map | `present`, `vid`, `pid`, `kind` (`"cdc"`, or `"cp210x"` for this fork's CP210x bridge), `owner` (nil when free), `attaches` |
| `serial.on_attach(fn)` | `fn(info)` when a device it may open is bound (reopen here). A second call replaces the handler. It is told to the add-ons running then; one that starts later looks at `serial.info()` |
| `port.on_data(fn)` → bool | `fn(data, info)`: `data` bytes, 1 KB at most a call; empty with `gap` true for a quiet line (once per quiet period). `info`: `gap` (idle_ms of quiet before these bytes, measured as they arrived in the USB RX task), `dropped` (bytes lost since the last call), `t_ms` (the first byte's arrival, ms since boot). A second call replaces the handler |
| `port.on_close(fn)` → bool | `fn(reason)`: `detached` (the device went: the port is closed, reopen from `on_attach`) or `released` (`close()`). A second call replaces the handler |
| `port.write(b)` → bytes written or nil | 512 bytes at most a call, 100 ms at most, 4 KB a second (bursts of 4 KB); nil and `serial.error()` `timeout`, `rate` or `closed` |
| `port.line(baud [, dtr, rts])` → bool | a new speed (bits, parity and stop kept), DTR and RTS in the same request |
| `port.close()` | gives the port back; its `on_close("released")` runs at once |

A port is an instance of a class no global names; its number is checked
on every call, so an old port does nothing (false, nil, `closed`). The
USB RX task writes what it reads into the holder's stream buffer
(`addon_sbuf.c`, pure: 2 KB and 32 segments, one writer and one reader,
no lock), kept in PSRAM and charged to the add-on (about 3.9 KB with the
delivery copy) while the port is open, and posts one coalesced `SERIAL`
message to the inbox. A segment starts at a gap, after a loss or when the
reader had taken everything, so each delivery's `gap`, `dropped` and
`t_ms` belong to its first byte; bytes the buffer cannot hold are
`dropped` in the next delivery. `addon_run` delivers 8 calls a pass at
most, between the rules' actions and the timers. The port is given back
when the add-on stops (sleep, a crash: nothing called, its VM goes). Once
its device went, bytes that still come (a device bound again under the
claim) are thrown away, `write()` and `line()` answer `closed`, and a
device bound is told to `on_attach` only after `on_close("detached")`.
An option of the wrong kind (`"vid": "0x10c4"`) raises `type_error`.

**An exception in a serial callback** (`on_data`, `on_close`,
`on_attach`) does not stop the add-on: it is counted (`serial_errors`
in `GET /api/addons`), logged as a W line (10 a run), and the add-on
goes on. A device's frames are input the add-on does not choose: with
the usual rule, three bad frames in 10 minutes would turn it off until
the next boot. Running past its time limit or its PSRAM stops it as
anywhere: a callback that runs past its deadline is stopped even where
an engine call caught it (`close()` running `on_close`), the exit thrown
on to the add-on's own call.

**Waits on I/O.** A binding that waits on the filesystem (`load()`) or
the serial port moves the callback's deadline on by its wait and is not
charged to the CPU share for it, 500 ms a call at most: past that the
deadline holds, so a loop of waits cannot keep `addon_run`.

**Own time, not wall time.** A call is charged the smaller of its wall
time less the credited waits, and `addon_run`'s own run time (FreeRTOS
run time stats, brought up to date by a yield) plus the waits past the
credit: time other tasks took the processor away is left out
(`addon_cpu_busy()`). At its deadline a callback gets what is left of its
limit in that time, but at most `ADDON_PREEMPT_GRACE_US` (2 s; 250 ms
until 2026-12-28, which stopped an add-on on the car while other work held
the processor) more wall time (`addon_deadline_more()`); a main file gets
none. While a stop, a remove or a disable waits, a callback gets no grace
and one already given ends at its limit and its I/O waits, so a stop is
not kept waiting; the longest call still fits the 3 s a stop waits
(asserted at build time). A call stopped with time left logs `it could
not finish within N ms: other work had the processor`, and a line with its
own time and its wall time (`meshtastic: 40 ms of its own time in 2240 ms`). Without run
time stats on esp_timer the engine logs a warning and charges wall time.

### Bluetooth (2026-12-28, v1: link state and one passive scan; v1.1: the scan is shared)

Registered with `ble.state` or `ble.scan` (`addon_bind_ble.c`; the scan
itself `addon_ble.c` (the subscriptions), `addon_ble_run.c` (deliveries) and `addon_ble_share_core.c` (the rules); the arbiter and its refusals are `ble_manager`'s,
its README "The scan arbiter"). Bluetooth is off by default, goes off at
sleep, in the config mode and when a station joins the access point, and
can vanish at any time: the module is there either way and says so.

| Call | What |
|---|---|
| `ble.state()` → map | `enabled` (Bluetooth is up **and its host is in sync**: `on_state {enabled: true}` means `ble.scan()` can succeed), `connected`, `secured`, `pairing` (open), `scanning` (**this add-on's** scan runs; it said anyone's in v1), `scanners` (add-ons that share the scan, 2026-12-28), `profile` (`lean`, `full`, `custom`) |
| `ble.on_state(fn)` | `fn(state)` when one of those changes (a connect, a disconnect, secured, Bluetooth on or off, a scan begun or ended); at most one call in 100 ms, with the latest state. `nil` takes it away |
| `ble.scan([opts,] fn)` → true or nil | `ble.scan` only. nil when refused, with a W line saying why (the arbiter's sentence, `this add-on is scanning already`, `4 add-ons are scanning already: the most that can share the scan`, `no memory for the scan`). `fn(adv)` per report |
| `ble.scan_stop()` → bool | `ble.scan` only; true when it was scanning |

`opts` (all optional): `interval_ms` 20..10240 (100), `window_ms` 3..interval
(30), `dup_filter` (a bool, **false** by default: the controller's duplicate filter off, so a beacon's repeats arrive; true gives each device once per scan on this build, which is cheaper), `uuids` (a list of up to 4 texts: `"180F"`, `"0000180F"` or 128 bits, any
case), `mfg` (a company id, 0..65535), `name_prefix` (15 characters),
`rssi_min` (dBm, -127..20), `max_rate` (1..20 reports a second, 10). **Every
filter that is set must match**; the UUIDs match when any one of them is in
the payload's UUID lists or is the UUID of its service data; the name
prefix is read from the complete name, else the short one. No filter: every
report passes (rate limits apply). A bad kind or range of an option raises
(`type_error`, `value_error`), like `serial.open`; `ble.scan` and
`ble.scan_stop` without `ble.scan` raise `permission_error`.

`adv` is `{addr: "aa:bb:cc:dd:ee:ff", addr_type: int, rssi: int, name: text
or nil, uuids: [texts], mfg: bytes or nil (the company id included), svc:
{uuid text: bytes}, data: bytes (the raw payload, 31 bytes at most)}`. A UUID
is `"180F"` when it is 16 bits, 8 upper case hex digits for 32 bits, else
`8-4-4-4-12` in lower case. The payload is read in C (`addon_ble_parse.c`):
flags, names, the 16, 32 and 128 bit lists, service data, manufacturer
data; a zero length ends it, a structure that runs past the end is skipped
with the rest, 8 UUIDs and 4 service data are kept.

**The path.** The NimBLE host task never waits for an add-on. With `dup_filter` false it is called for every advertisement in range (hundreds a second in a busy place) and does the parse, the filter and a copy for each, in the host task's time: the C-side filter, the coalescing and `max_rate` bound what reaches Berry, not that cost. Set `dup_filter` true when each device once is enough. In its
callback it reads the payload, applies the filter (so a report that does
not match costs the add-on nothing), and puts the report in a table of 16
places in the add-on's PSRAM (under 1 KB, charged to its cap) under a
spin lock of a few microseconds, then wakes `addon_run`. A report from an
address the table holds **replaces** it (the latest per address, in its
old place in the order); a report from a 17th address while all 16 places
are held is dropped and counted. `addon_run` takes the oldest held report
at most `max_rate` times a second (a token bucket of one token that starts
with one: no window of a second holds more than `max_rate` deliveries, 2026-12-28), 8 a pass at most, and calls `fn` charged to the add-on's CPU share
and callback limit like any call. An exception in `fn` or `on_state` is
counted and logged and the add-on goes on; its time and memory limits stop
it as anywhere.

**When it ends.** The scan ends when the add-on calls `ble.scan_stop()`,
stops, crashes, is disabled or uninstalled, at sleep (`addon_manager_stop`),
and when Bluetooth goes off (`ble_manager` ends it before the host stops;
`on_state` then says `scanning: false`, `enabled: false`). The table is freed
after `ble_manager_scan_stop()`, whose barrier means no report is in flight.
A scan is not restarted when Bluetooth comes back: the add-on asks again
(`on_state` tells it). A stopped add-on is called nothing.

`GET /api/addons`: `ble: {scanning, reports, dropped, errors}` for an
add-on with either permission (`reports` given to it, `dropped` lost to the
full table, `errors` exceptions in its ble callbacks; the counts are of its
last scan, kept after it ends). Security log: none, a scan only reads. A
W line on a start or stop and one on a refusal, one in 10 s per add-on at most of each kind.

**A shared scan (2026-12-28, v1.1).** Add-ons do not queue for the radio:
they share it. addon_manager is one owner of `ble_manager`'s arbiter, named
`addons` (firmware owners and the add-ons as a group still take turns, and
`addon:<id>` names are not passed to it any more); each add-on that calls
`ble.scan` is a **subscription**, up to `ADDON_BLE_SUBS_MAX` (4), and keeps
its own filter, its 16 place table in its PSRAM (about 1.4 KB with the
64 address seen-set, was under 1 KB; charged to its cap), its rate bucket and `max_rate`,
its counts and its callback. The controller scan is the **union**:

- window and interval of the subscription with the highest duty
  (window/interval), a tie to the shorter interval (the defaults, 100 and 30
  ms, are filled in first);
- the controller's duplicate filter is on only if every subscription asks
  for it. One that asks while the controller runs without it gets the same
  in software: each address once per **controller scan** in its seen-set
  (on this build the controller's scan restarts by itself every few seconds,
  so "once" means once in a few seconds, as with the controller's own filter;
  the set is emptied whenever the controller scan starts, by us or by
  `ble_manager`'s restart, which `ble_manager_scan_restarts()` counts; 64 addresses
  with their type; when full the oldest is forgotten, so a busy place repeats
  an address now and then, it is not cut off);
- a join or a leave that changes the merged parameters **stops the
  controller scan and starts it again** (a gap of a few ms; reports in flight
  are dropped by ble_manager's generation gate). When the restart for a join
  is refused the scan is put back as it was and the joiner gets the sentence;
  when that fails too every subscription ends and the add-ons are told
  through `on_state`.

The host task parses a report once, then runs each subscription's filter on
it and gives only the matching ones a copy (at most 4, no waiting). A table
is freed after the host task has let go of it: a subscription is hidden from
the host task under the spin lock and `addon_run` waits until its busy count
is 0 (never the host task), then the controller scan's own barrier
(`ble_manager_scan_stop`) when the last one leaves. A controller scan
that ends by itself (its own timeout, a preemption by the host) is
restarted by `ble_manager` under the owner `addons` with the same
parameters and callback, so the subscriptions see nothing of it: no
`on_state` call, no gap in their state. The scan ends with the
last subscription; Bluetooth going off, a host reset, sleep and a firmware
owner taking the arbiter end all of them. `GET /api/ble` shows
`scan_owner: "addons"` and `scan_addons: [ids]` (`ble_manager` asks
addon_manager through `ble_manager_set_scan_users_cb`; the list is only there
with an add-on listening). Refused: `this add-on is scanning already`, and
for a fifth add-on `4 add-ons are scanning already: the most that can share
the scan` (the sentence `another add-on is scanning: one Bluetooth scan at a
time` is gone).

**Declared needs and the combination check (2026-12-28, scan rows).** The
manifest may carry a `ble` block, optional (`addon_manifest_ble.c`):

```json
"ble": { "scan": true, "connect": "none", "lease_s": 20, "every_s": 60 }
```

Without a block an add-on counts as `scan: true` when it asks for `ble.scan`
(`ble.state` alone only listens to the link and is not a scanner). With a
block the block and the permission must agree: `scan` false with `ble.scan`
is refused (`ble.scan is false but the permission ble.scan is asked for`),
and so is `scan` true without it (`ble.scan is true but the permission
ble.scan is not asked for`). `connect` is `"none"`, `"lease"`
or `"long"` (2026-12-30: all three are accepted now, see "Connecting"); the
block and the permission `ble.connect` must agree like the scan's do:
`ble.connect is "none" but the permission ble.connect is asked for` and
`ble.connect is "lease" but the permission ble.connect is not asked for` (the
same with `"long"`). Without a block, the permission means `"lease"` with
`lease_s` 20 and `every_s` 60. `lease_s` and `every_s` are for `"lease"`
(a `"long"` connection has neither limit applied: `every_s` is a lease's only,
2026-12-30). `lease_s` (1..60, the firmware's cap) and `every_s`
(1..86400) are checked together: `ble.lease_s must be a whole
number from 1 to 60`, `ble.every_s must be a whole number from 1 to 86400`,
`ble.every_s must not be less than ble.lease_s`; `ble must be an object`,
`ble.scan must be true or false`, `ble.connect must be "none", "lease" or
"long"`. Unknown keys of the block are skipped.

`addon_ble_check()` (pure, `addon_ble_check.c`) judges the installed and
enabled add-ons (not invalid, disabled or removed) against the Bluetooth
settings and answers findings of a level (`block`, `warn`, `info`) and one
plain sentence. `<names>` reads "a, b and c" (after "Disable one of", "a, b or
c"), and the verb follows the count ("fridge needs", "fridge and meat need").
The scan rows: `block` `<names> need Bluetooth, which is off
(Bluetooth settings)`; `block` `<names> need the full Bluetooth RAM profile
(Bluetooth settings), then a restart` (the lean profile); `block` `5 add-ons
want to scan; 4 can share it. Disable one of: <names>` (4 is
`ADDON_BLE_SUBS_MAX`, the same constant the runtime refuses with); `info`
`<names> stop hearing Bluetooth while someone is connected to the WiCAN's own
Wi-Fi` (`interface_manager_ap_ble_exclusive()`). Nothing is said when no
add-on needs Bluetooth. The connection rows (two long connections, leases
that add up, a phone) come with the connections. `GET /api/addons` carries
the findings as `ble_check: [{level, text}]` (empty when clean) and the
Add-ons page shows them as banners above the list, and "Bluetooth: scanning
(shared with N)" under a scanning add-on. The firmware has no install route:
add-ons arrive as files, so there is no install answer to carry the findings;
the page shows them after the next restart and whenever the list is read.
The check only predicts: the runtime refusals stay and say exactly why.

**Still out** (connecting is in since 2026-12-30, below): pairing and encrypted
links, an active scan, advertising from an add-on, add-on characteristics
(a GATT server) and manifest-side filter limits (`ble.scan:<uuid>`).

#### Connecting (round 2, 2026-12-30)

With the permission `ble.connect` an add-on connects to a Bluetooth LE device
and reads, writes and subscribes. `addon_bind_ble_conn.c` is the Berry side,
`addon_ble_conn.c` and `addon_ble_conn_run.c` the link and its deliveries,
`addon_ble_conn_core.c` and `addon_ble_conn_q.c` (the event queue) the pure rules (host-tested). The link itself,
the GATT work and the refusals of the request calls are `ble_manager`'s
central (its README, "The central"); the owner name is `addon:<id>`, so an
add-on can reach its own link only. **No pairing**: a device that asks for
encryption ends the link, and `on_disconnect` says `pairing_refused`.

| Call | What |
|---|---|
| `ble.connect(addr[, opts], fn)` → true or nil | `addr` is `"aa:bb:cc:dd:ee:ff"`, optionally followed by ` public` or ` random` (2026-12-31: a `ble_device` setting's value goes in as it is); `opts` `addr_type` (`"public"` or `"random"`; the type of the last scan report of that address, else public; given with a suffix that says the other, it raises `ble.connect: the address says random but addr_type says public`, or the reverse) and `timeout_ms` (1000..10000, 5000). `fn(ok, info)` runs later: `ok` true with `info.mtu`, or false with `info.reason` (`timeout`, `connect_failed (HCI 0x3e)`, `cancelled`, `no_room`, ...). nil with a W line when refused at once |
| `ble.read(svc, chr, fn)` → true or nil | `fn(data, nil)` (a `bytes`) or `fn(nil, err)`; `err` is ble_manager's word (`not_found`, `timeout`, `read_not_permitted`, `insufficient_authentication`, ...) |
| `ble.write(svc, chr, data[, opts][, fn])` → true or nil | `data` bytes or string; `opts` `{response: true}`; `fn(ok, err)` |
| `ble.subscribe(svc, chr, fn[, opts])` → true or nil | `fn(data, gap)` for each notification or indication; 8 characteristics at most. `opts` `{stream: true}` (2026-12-31) keeps every notification in order instead of letting the newest replace the one waiting; `gap` is true when a notification of this characteristic was replaced or dropped since the last one delivered ("Streams" below). A handler declared with one parameter still works. Subscribing again changes the mode |
| `ble.unsubscribe(svc, chr)` → true or nil | |
| `ble.services(fn)` → true or nil | what the device offers, without a UUID to ask for (2026-12-31, "Discovery" below): `fn(list, nil, more)` or `fn(nil, err)`; one at a time |
| `ble.disconnect()` → bool | true when a link was open or being made |
| `ble.connected()` → bool | the link is up |
| `ble.on_disconnect(fn)` | `fn(reason)` once per link that was up: `lease_over` (the lease ended), `closed` (the add-on's own `ble.disconnect()`), `peer` (the device or the radio ended it), `timeout` (supervision timeout, HCI 0x08), `pairing_refused`, `bluetooth_off`. `nil` takes it away |

`svc` and `chr` are UUIDs in text (16, 32 or 128 bit). A UUID that is none, an
address that is none and a wrong kind of argument raise (`ble.connect: the
address must be like aa:bb:cc:dd:ee:ff`, `ble.connect: addr_type must be
"public" or "random"`, `ble.connect: timeout_ms must be 1000..10000`,
`ble.<call>: a service or characteristic is not a UUID`). A refused call
answers nil and writes a W line (one in 10 s of each kind):
`ble.connect refused: <why>` with `ble.connect needs the permission
ble.connect`, `this add-on has a connection already`, `the next connect is
allowed in N s (every_s)` or ble_manager's sentence; `ble.<call>: not
connected`; `ble.<call> refused: <why>`.

**One link per add-on; the lease.** Two links in all (`BLE_MANAGER_CENTRAL_MAX`),
and a lease's connect needs `every_s` seconds since the last one that was not
refused (60 by default; the first one is free). **`every_s` is a lease's only**:
a `"long"` connection has none. It counts across the add-on's restarts (it
protects the device from a crash loop), but not from another add-on's attempt
in the same slot. With `"lease"` the firmware ends the
link `lease_s` seconds after it came up (20 by default, 60 at most) and says
`lease_over` (unless events wait in the queue, which are delivered first, for a
second at most; and if the device ended the link first, `on_disconnect` says
`peer` or `timeout`, not `lease_over`); with `"long"` it stays until the add-on or
the device ends it. When a link ends, all its callbacks (subscriptions, a
connect's) are dropped, with or without an `on_disconnect`.
`ble.disconnect()`, the add-on stopping (a restart, a disable, a crash,
Bluetooth off) and the lease all end the link, and the add-on's pending
callbacks are forgotten with it.

**Events.** The central calls the add-on's glue on the NimBLE host task; the
glue copies the event into a queue of the add-on (8 entries, a value up to 256
bytes, in PSRAM) and wakes `addon_run`, which delivers each under the add-on's
deadline and CPU share. A notification of a characteristic that has one waiting
replaces it (the latest value wins; not in stream mode, below); the connect, disconnect, read, write and
subscribe answers are never replaced. A value of more than 256 bytes is cut
(W line `ble: a value of N bytes was cut to 256`). When the queue is full the
oldest notification goes (counted in `notifies_dropped`); with none to drop the
link is ended with the W line `ble: event queue full, connection ended`.

**Streams (2026-12-31).** The latest-wins rule is right for a sensor value and
wrong for a protocol whose frame spans several notifications (a 300-byte frame
over an MTU of 247 comes as two or more): a replaced notification loses half a
frame. `ble.subscribe(svc, chr, fn, {stream: true})` marks the characteristic
as a stream: each of its notifications is queued in order and none replaces
another (the queue, 8 x 256 bytes, is the same). When the queue is full the
rule above stands, the oldest waiting notification goes (of any characteristic)
and `notifies_dropped` counts it. `fn(data, gap)`: `gap` is true when at least
one notification of this characteristic was replaced or dropped since the last
one delivered to `fn`, so a stream parser knows to throw away a half-built
frame and wait for the next start; plain subscriptions get `gap` too (true when
the value replaced an older one). `opts` is a map with the one key `stream`
(true or false, default false); another key raises `value_error` (`ble.subscribe:
unknown option <key>: the only one is stream`), a `stream` that is not a bool
raises `type_error` (`ble.subscribe: stream must be true or false`). The
host task reads the stream flag from the subscription table under the same
spin lock as the queue (`ble_mux`), and every write of the table (subscribe,
unsubscribe, a failed subscribe, the end of the link) takes that lock too
(`addon_ble_conn.c`). A fourth argument of `nil` means no options. Subscribing
again changes the mode, a refused subscribe leaves it as it was. When a stream
subscription is switched to plain with notifications waiting, the newest takes
the oldest's place and the others of that characteristic go (each counted in
`notifies_dropped`), so the order stays. The gap marks (8, one per
characteristic) are forgotten when the characteristic is unsubscribed and when the
link ends; a full table gives up the mark of a characteristic that is no longer
subscribed first. The queue rules and the gap marks are in `addon_ble_conn_q.c`
(pure, host-tested), the subscription table in `addon_ble_conn_core.c`.

**Reporting.** `GET /api/addons` `ble` object: `connected` (a link is up),
`connects` (links that came up), `connect_fails` (not counting `cancelled`),
`notifies_dropped`. `ble.state()` has `connected_devices` (this add-on's links,
0 or 1). The combination check (above) has the connection rows: `<names> need
Bluetooth connections, which need the full Bluetooth RAM profile (Bluetooth
settings), then a restart` (block), `3 add-ons want a long Bluetooth
connection; 2 can be held. Disable one of: <names>` (block, more than 2 long), `<names> share
2 Bluetooth connections with leases; a connect may be refused while the others
are open` (warn), `<names> lose their Bluetooth connection while someone is
connected to the WiCAN's own Wi-Fi` (info); the "off" row names scanners and
connectors together. The findings list holds 8 rows now (`ADDON_BC_MAX`), a
row 400 characters.

#### Discovery (2026-12-31): `ble.services` and `usb.devices`

An add-on that helps with a device nobody has a manual for needs to list what
the device offers. Two bindings, both read only.

**`ble.services(fn)`** (permission `ble.connect`; `addon_bind_ble_conn.c`,
`addon_bind_ble_disc.c`, the pure rules in `addon_ble_disc_core.c`). While the
add-on's link is up it asks the device for every primary service and its
characteristics (`ble_manager_central_discover()`, one answer event). Without a
link it answers nil with the W line `ble.services: not connected`, like the other
calls. The answer comes later on `addon_run`:

- `fn(list, nil, more)`: `list` is a list of services, `[{uuid, handle,
  chars: [{uuid, handle, props}]}]`; `props` is a list of words for the bits set, in
  the order of the bits: `broadcast` (0x01), `read` (0x02), `write_no_response`
  (0x04), `write` (0x08), `notify` (0x10), `indicate` (0x20), `signed_write`
  (0x40), `extended` (0x80). `handle` is the service's start handle and the
  characteristic's value handle. `more` is true when the list was cut (24 services
  or 128 entries, service and characteristic entries together, whichever comes first).
- `fn(nil, err)`: `err` is ble_manager's word, as `ble.read` gives (`timeout`,
  `disconnected`, ...). A link that ends or Bluetooth that goes off before the answer
  gives it once, like a read that waits.

`uuid` is the text `ble.read`, `ble.write` and `ble.subscribe` accept and the `ble`
module prints elsewhere: 4 hex digits (upper case) for a UUID on the Bluetooth base,
8 for a 32-bit one, else the 36 characters lower case, so it goes straight back into
those calls. One discovery runs at a time per add-on: a second call while one waits
answers nil with `ble.services refused: a discovery is running already`; asking again
in the callback is fine. The result holds nothing that names a person: no address, no
device name.

*Memory.* The host task copies the entries into a buffer of the connection (128
entries of 20 bytes, 2,560 bytes, PSRAM, counted against the add-on, made at the first
`ble.services` and freed with the connection); one event in the 8-entry queue says
the list is ready. The Berry list is built on `addon_run` under the add-on's own
memory cap and CPU share: estimated at about 0.25 KB an entry on the device, so
about 32 KB for a full 128 (the PC harness, 64-bit, peaked near 0.45 KB an entry);
an add-on that discovers a large device needs `psram_kb` of 64 or more, and one that
runs out of memory while it is built is stopped like any other (`oom`).

**`usb.devices()`** (permission `usb.info`, new; `addon_bind_usb.c`, the words in
`addon_usb_core.c`). The `usb` module exists only with the permission. It returns a
list with 0 or 1 map (the one port): nothing attached is `[]`.

```
{vid:"239a", pid:"4405", class, subclass, protocol,            numbers: the device's own
 class_name, usb:"2.00", version:"1.00", speed, configs,       words and text, see below
 product,                                                      text, "" when it has none
 interfaces:[{number, alt, class, subclass, protocol, class_name,
              endpoints, ep:[{addr, dir, type, max_packet}], driver}],
 more_interfaces}
```

`vid` and `pid` are 4 lower case hex digits. `class_name` is one of `cdc` (0x02 and 0x0A),
`hid`, `msc`, `hub`, `vendor`, `audio`, `video`, `printer`, `wireless`, `misc`, `app`,
else `other`; for the device it is its own class's word, or when the device class is
0 the first interface's. `usb` and `version` are the BCD numbers as text (0x0200 is
`"2.00"`). `speed` is `low`, `full` or `high`, else `unknown`. `ep` holds the first 4
endpoints of an interface (`endpoints` is the device's own count); `addr` is the
endpoint address as a number, `dir` is `in` or `out`, `type` is `control`, `iso`,
`bulk` or `interrupt`. `interfaces` holds the first 8 of the active configuration and
`more_interfaces` says more were cut. `driver` is the WiCAN class driver bound to the
interface (`""`: none). A copy of what `usb_eth_host` read when the device was
mounted: no USB traffic, nothing opened, and no serial number (the snapshot has
none). No manufacturer either: CherryUSB reads it into a buffer it reuses for the
serial number, so it is left out rather than given as an empty text.

Limits of the USB stack (CherryUSB, `usbh_core.c`): a device with an interface of 4
or more endpoints, an interface number of 8 or more, or a second alternate setting
is refused at enumeration, never mounted, and so not in the list (`[]` with the
port's light on). The cuts above are a guard against a device that miscounts.

Memory: `ble.services` builds the whole list inside the add-on's own heap before
`fn` runs. An add-on too close to its `psram_kb` cap can run out while the list is
built; it is then stopped like any add-on out of memory (`oom`) and `fn` does not
run. Leave about 32 KB free (estimated) for a device with 128 entries.

### How the hooks reach the add-on

The readers never enter a VM. A status, a value and the settings are C
copies in the add-on's slot (PSRAM), written by the bindings on
`addon_run` and read under the engine's spinlock by the event_manager
task: a status reader reads a bool, the value reader copies one value and
renders it. A rule's action is fire and forget: its run (on the
dispatcher, inline) claims an entry of the engine's action queue (16,
PSRAM) under the lock, copies the rendered `with` into it outside the
lock, and commits it (the lock is held for a few bytes; addon_run takes
only a committed entry and copies it out before the entry is freed), and
returns; `addon_run` runs the handler later in the
add-on's VM, under the same deadline and CPU share as a timer's callback.
The action never waits: it answers
- `ESP_ERR_INVALID_STATE` while the add-on is not running (starting,
  stopping, stopped, crashed, disabled), so the rule's log line says why;
- `ESP_ERR_NOT_FOUND` before `on_action()` named a handler, and
  `ESP_ERR_NO_MEM` when the queue is full: both dropped and counted
  (`actions_dropped` in `GET /api/addons`; rule actions and script `action()`
  calls alike), as is an action queued for a
  run of the add-on that ended before it ran (dropped when `addon_run`
  takes it).

**Texts in an action's arguments (2026-12-28).** A rule's `with` text, or a
script's, goes into a pool of the queued message, not into each argument:
255 bytes at most for one text and 512 for all the texts of one action
together (each NUL included). A longer text, or one longer than the room
left in the pool, is cut to fit at a UTF-8 character boundary, never in the
middle of a character; when the pool has no room at all (not even for an
empty text) the argument is left out like any unsupported member. The
handler's map has the whole (cut) text. Numbers and bools take no room in
the pool. Values set by `set_value()` keep 47 characters. PSRAM: a queued
message grows from about 590 to about 780 bytes, so the queue of 16 and
the copy `addon_run` keeps take about 3 KB more (computed from the
structs, not measured).

**From a script (2026-12-28).** The actions an add-on registers can be run
from a Berry script with `action("<id>.<name>", {args})` (script_engine,
event_manager's `any_task`): the call only queues, under the same lock, so
it is safe from the script's task. The text rules above apply (a reply of
200 bytes arrives whole); the answer is true once queued, and nil with
one warning line when the add-on does not run, has no handler or the queue
is full. A script may call `action()` 4 times a second at most, all
scripts together (a fifth is refused with `too many calls (4 a second)`),
so it cannot crowd the rules out of the queue of 16.

`addon_run` looks at a stop between two calls, never at an action's
wake-up: a stream of actions does not hold back the starts, the timers
or the restarts.

**When an add-on stops** (crashed, disabled, sleep): first, in one step
under the lock, it takes no more actions, its run number moves on, its
statuses go false (each one that was on gets a `status_changed` hint:
the LED and `status.changed` follow), its values go missing and its
handlers go; then its VM is deleted. Its source, statuses, actions and value
reader stay registered (the registries are init-time). When it starts
again its handlers are gone until its main file sets them, and its
caches start empty.

### Limits and what happens past them

| Limit | How | Then |
|---|---|---|
| PSRAM | every block of the VM is charged to the add-on (Berry's heap hook, `berry_port.h`); past `psram_kb` the block is refused, Berry collects garbage and tries once more, then raises a memory error inside the protected call | stopped, `oom` |
| a callback's time | its own time (above); Berry's observability hook every 4096 instructions (under 1 ms); past the deadline it ends the call with `be_exit()`, which Berry's `except` cannot catch (a raised `timeout_error` can be: a loop that catches every error kept going) | stopped, `timeout` |
| the main file's time | 2 s | stopped, `timeout` |
| CPU share | the callbacks' own time (above) in a 10 s window, judged at each callback | stopped, `cpu` |
| an error the add-on did not catch | | stopped, `exception`, with Berry's message |
| memory left behind | the meter after the VM is deleted | a W line; the meter starts at 0 again |
| PSRAM free at its start | its cap plus 256 KB must be free | 2026-12-30: stopped, `no_psram` (detail `there is not enough PSRAM free to start it`), tried again after 10 s like a crash but **not counted** toward `auto_disable_crashes` or the 3-in-10-minutes limit: its code never ran, and a moment of low memory must not disable it for good |

Each start is an I line: `<id> <version> running (<n> of <cap> KB of
PSRAM, <size> bytes compiled in <ms> ms)`.

A stopped add-on's VM is deleted and its timers go; the event
`addon.stopped {id, reason}` is published (a declared source: a rule can
act on it). It starts again 10 s later. Its third crash within 10 minutes
leaves it `disabled` until the next boot only when `auto_disable_crashes`
is 0; otherwise its `auto_disable_crashes`-th crash in a row (2026-12-24,
default 3) disables it for good until a user enables it (below, "Disable and enable"). At sleep every add-on is
stopped (`stopped`, `sleep`).

**Internal RAM, zero by construction.** The VMs' heap is PSRAM
(`heap_caps_malloc(MALLOC_CAP_SPIRAM)` in `berry_esp_port.c`), the
engine's buffers are PSRAM `.bss` or `heap_caps_malloc(...SPIRAM)`, and
nothing on the add-on path calls plain `malloc`, `strdup` or cJSON (a
plain malloc of 32 bytes or less lands in internal RAM,
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`): the manifest is read by a scanner
of its own (`addon_json.c`) that allocates nothing. The hooks keep to
that: their caches and the action queue are PSRAM `.bss`, an action's
arguments are copied out of the rule's cJSON (event_manager's) without
allocating, and the settings descriptor's field table is PSRAM `.bss`
(settings_manager's own schema JSON goes through cJSON, which main routes
to PSRAM).

## API

| Function | What |
|---|---|
| `addon_manager_init()` | log descriptor, the `addon.stopped` source, `GET /api/addons`; reads `/data/addons` and each manifest, and registers what each accepted add-on offers (all of it or none); from `ext_manager_init_late()`, before the settings apply pass |
| `addon_manager_start()` | creates the task, which starts the add-ons; from `ext_manager_start_late()` |
| `addon_manager_stop()` | every add-on stopped (sleep); the task looks at its inbox between callbacks and between starts, so it waits 3 s at most (a main file runs 2 s at most, a callback gets no grace while a stop waits); from `ext_manager_stop()` |
| `addon_manager_list(out, max)` | a copy of the add-ons' state (`addon_info_t`; since 2026-12-30 with `installed_version_pending`: the version of a package installed this boot that waits for a restart, from the `replaced` mark of an upgrade, "" when none); any task |
| `addon_manager_install_buffer(pkg, len, opts, result)` | install a `.wca` package that is already in memory, through the route's own flow (2026-12-30; "Install from a buffer" below); `addon_install_buffer.c` |
| `addon_manager_install_busy()` | an install is running or claimed (the composition root's restart hold asks it; 2026-12-30) |
| `addon_manager_package_max()` | the largest package, 204800 bytes (`ADDON_WCA_MAX`) |
| `addon_manager_perms_parse(names, n, out, why, cap)` | permission names into an `addon_perms_t`, with the manifest's table and sentences (2026-12-30; pure, `addon_perm_core.c`) |
| `addon_manager_perms_added(old, neu, names_out, cap)` | how many permissions the new set has that the old one does not cover, and their names, comma separated (2026-12-30; pure) |
| `addon_manager_firmware_ok(min_fw, running)` | whether the running firmware meets a release list's `min_fw`, a bare `X.Y.Z[-alfa.N|-beta.N]`: the rule an install applies to a package's `firmware` field `>=<min_fw>` (2026-12-30; pure, `addon_wca_check.c`; addon_update asks it) |
| `DELETE /api/addons/<id>[/settings]` | uninstall, and remove the saved settings (above); registered with `GET /api/addons` by `addon_http_register()` |
| `GET /api/addons/<id>/ui` | the add-on's `ui.json`, streamed unparsed (2026-12-28; below); `addon_ui.c`, registered by `addon_http_register()` |
| `POST /api/addons/<id>/disable`, `/enable` | disable (stop now, not started at boot) and enable (starts after a restart), 2026-12-24; `addon_disable.c`, registered by `addon_http_register()` |
| `POST`, `GET`, `DELETE /api/addons/<id>/find` | the Bluetooth device picker: start a search for one `ble_device` setting, read the devices found, end it (2026-12-31; "The device picker" below); `addon_ble_pick_http.c`, dispatched by the three wildcard routes of `addon_http_register()` |
| `POST /api/addons/<id>/restart` | restart one add-on, its settings read again (2026-12-29; below); `addon_restart.c`, dispatched by the wildcard POST route of `addon_http_register()` |
| `addon_manager_restart(slot)` | the engine's end of it: same handshake and waits as the uninstall and the disable; `ESP_ERR_INVALID_STATE` without the task or while another change is under way |
| `POST /api/addons/install` | install or upgrade from a `.wca` package (2026-12-29; below); `addon_install_http.c` (the flow: `addon_install.c`), dispatched by the wildcard POST route of `addon_http_register()` |
| `addon_install_recover()` | boot, before the folder scan: finish or undo an interrupted install (`.old_<id>`, `.inst`; `addon_install_recover.c`) |
| `addon_manager_set_logger_sink(fn)` | where `logger.write()` goes: `fn(source, name, value)` → `esp_err_t`, on the `addon_run` task, never blocking; main wires it to data_logger (2026-12-18). NULL: the writes answer false, `no_logger` |
| `ADDON_MAX` | 8 add-ons |

`GET /api/addons`, the two `DELETE` routes and the `POST` disable and
enable below: see the firmware's `components/HTTP_API.md` §6e12b.

### Settings on install and uninstall (2026-12-18, the API half)

Found on the car: deleting an add-on's files left its settings section
`addon_<id>`, a reinstall picked the old values up without a word, and
before the add-on loaded, its section could not be reset (`PUT` gave 404:
settings_manager keeps a section nothing registers, and could neither list
nor remove it). Design: `docs/PLAN_mesh_addon.md` section 4.6. This half
is the API; the install of a `.wca` package is below (2026-12-29).

| Route | Answer |
|---|---|
| `DELETE /api/addons/<id>?settings=keep\|delete` | uninstall. `200 {"removed":"<id>","settings":"kept"\|"deleted"}`. 2026-12-30: with `delete` the add-on's folder on the SD card, `/sd/addons/<id>/` (the `sd` permission), goes too; `keep` leaves it ("keep my data"). With `delete` and no card mounted the folder stays, the log says so and the answer has `"sd":"not_mounted"` |
| `DELETE /api/addons/<id>/settings` | remove the saved settings section. `200 {"removed":"<id>","settings":"deleted"}` |
| `GET /api/addons` | gains `"leftover_settings":[{"id":"old","bytes":142}]` |

The refusals, word for word (a JSON `{"error": ...}`):
- `400` `settings must be keep or delete (keep saves the add-on's settings for a later install, delete removes them)`: `settings` missing, empty, or any other value (case matters; the first `settings=` of the query counts);
- `400` `id must be 1 to 15 of a-z, 0-9 and _`;
- `404` `no add-on with this id`: no loaded add-on and no folder `/data/addons/<id>/`; `404` `no saved settings for this add-on` (the settings route); `404` `no such route` for any other path under `/api/addons/`;
- `409` `the add-on is installed: uninstall it before deleting its settings` (the settings route, for any add-on that is not `removed`); `409` while another uninstall is stopping an add-on;
- `500` when it did not stop in 5 s, or its files or its settings could not be removed (the sentence says which and ends with what to do: `try again`, or delete the saved settings from the list); 2026-12-30: `the add-on was uninstalled, but its folder on the SD card could not be removed: remove /sd/addons/<id> from the card` (`delete` only).

**Uninstall** stops the add-on on the `addon_run` task (the stop path of a
sleep: its serial port, statuses, VM, timers and store are given back; the
store is written first), then removes `/data/addons/<id>/` with every file
(`filesystem_delete_tree`, through the flash worker like every `/data`
write), then with `delete` its section and (2026-12-30) its folder on the SD card, `/sd/addons/<id>/` (`filesystem_delete_tree`; a later add-on of the same id with the `sd` permission would otherwise find the files and start with its quota used). The add-on's registrations
(statuses, actions, values, its settings descriptor) are init-time and stay
until the next restart: its slot reads `state: "removed"` (and takes one of
the 8 slots) until then, and its settings section, if kept, is a leftover
only once the folder is gone, which is at once. An add-on that was never
loaded (a folder added after boot, or refused) is removed the same way,
without the stop. The settings deletion is a record of the security log's
change class (`settings`, detail `addon_<id>`); the uninstall itself is an
I line (`<id> uninstalled (N files removed, settings kept|deleted)`), and
since 2026-12-24 a record of the security log's change class too
(`addon_state`, detail `<id> uninstalled`).

**Leftovers.** `leftover_settings` lists the stored sections named
`addon_<id>` (a valid id) whose folder is not in `/data/addons` (48 sections
and 32 folders looked at, 24 listed). `DELETE /api/addons/<id>/settings`
removes one, and the section of an add-on in state `removed`. For an
installed add-on, running or disabled, it is `409` (2026-12-24: it would be
reset on the live copy only, and the add-on would keep running on the old
values; before, a disabled one was allowed). settings_manager
puts a registered section's live copy back to the defaults and the add-on
keeps what it started with until the next restart.

**Kept settings are checked at load** (`addon_settings_check.c`, pure).
settings_manager did not do this: a stored value the schema refuses sent
the **whole** section back to its defaults (one W line from it), and a key
the manifest no longer declares was kept for ever. The descriptor of an
add-on now has an `on_stored` hook (settings_manager, new), called at boot
on the stored object before it is filled and validated: a key the manifest
does not declare is dropped, and a value of the wrong type (an int that is
not a whole number, a bool that is not `true`/`false`, a text that is not
a text), out of its `min`/`max` or longer than its `max_len` bytes goes back
to its default, each with one W line `<id>: saved setting <key> <why>`
(`is not in the manifest: dropped`, `is not a whole number from 1 to 3600:
the default 10 is used`, ...). The good values are kept and the repaired
object is persisted. It is the same check for a section that was kept
through an uninstall and for an upgrade with a new manifest.

### The settings page (ui.json), 2026-12-28

An add-on can ship `ui.json` next to its `manifest.json`. It says how the web
UI shows the add-on's settings: labels, help, groups, pickers. It is only
presentation. It changes nothing about validation (the manifest's types and
limits still decide what the device accepts), costs the add-on no RAM and is
never read by the engine. Without it the Add-ons page lists the settings by
key, in manifest order, with a control that fits each type.

`GET /api/addons/<id>/ui` streams the file as `application/json`, unparsed,
in 1 KB chunks. It works for any add-on folder: running, stopped, crashed or
disabled. Same sign-in as `GET /api/addons`. Refusals, as `{"error":"..."}`:

| Status | Sentence |
|---|---|
| 400 | `id must be 1 to 15 of a-z, 0-9 and _` |
| 404 | `no add-on with this id` (no folder) |
| 404 | `this add-on has no ui.json` |
| 413 | `ui.json is larger than the setting ui_max_kb (section addons) allows` (the cap is `ui_max_kb`, 4 to 64 KB, 16 by default) |

The page reads `ui.json`, the settings values (`GET /api/settings/addon_<id>`)
and the schema (`.../schema`, for min, max and maxLength). Save sends the
whole section, then offers to restart the add-on (a `running`, `crashed` or
`stopped` one; `POST .../restart`, above) or, for any other state, the WiCAN: an
add-on reads its settings when it starts.

```json
{
  "ui": 1,
  "intro": "one line shown above the settings",
  "groups": [
    { "title": "Radio", "intro": "optional line", "advanced": false,
      "show_if": { "key": "enabled", "equals": true },
      "fields": [ { "key": "window_s", "label": "Code valid for", "unit": "s" } ] }
  ]
}
```

- `ui` must be 1. Unknown keys are ignored (a later version may add some). A
  field whose `key` is not a setting of the manifest is skipped, with a
  warning in the browser's console.
- A group has a `title`, an optional `intro`, `fields`, `advanced` (true: folded
  under "Advanced") and `show_if`.
- `show_if` (on a group or a field): `{"key": k, "equals": v}` or
  `{"key": k, "not": v}`, judged live against the values being edited.

Fields. `key` is a setting of the manifest (not for `rows`). `label` (60
characters at most), `help` (400, shown under the field), `placeholder` and
`unit` (after a number) are optional. `kind` is optional: left out, it comes
from the setting's type (bool: `toggle`, int: `number`, string: `text`).

| `kind` | Setting type | What it is |
|---|---|---|
| `toggle` | bool | a switch |
| `number` | int | a box with the unit; a slider when min and max are close |
| `text` | string | a text box |
| `choice` | string, int | a list: `choices: [{"value": v, "label": "..."}]`, or `choices_from: "<rows id>"` (the first column of that `rows` field, e.g. the allowed names); `empty_label` names the value "" |
| `words` | string | a comma list edited as chips. `upper: true` upper-cases entries, `pattern` (a JS regex source) checks each one |
| `scripts` | string | chips picked from `GET /api/scripts`. `prefix: "mesh_"` lists only scripts that start with it and stores the name without the prefix and `.be` (`mesh_LOCK.be` is `LOCK`). A stored word with no script is kept and marked "no script on the unit"; a name can also be typed |
| `value` | string | one car value picked from `GET /api/autopid` (with its unit), or typed |
| `pattern` | string | a text that must match `regex`; `example` is shown in the error ("Write it like !a1b2c3d4.") |
| `ble_device` | string with `format: "ble_device"` | a text box with the address and a **Find device** button that lists the devices around (2026-12-31; "The device picker" below). Chosen by itself for a `ble_device` setting, so `ui.json` needs no entry; `kind: "ble_device"` names it on a plain string |
| `rows` | string, one per key | numbered keys edited as one table, below |

`words` and `scripts` take `exclusive_with: ["<key>", ...]` (2026-12-30): other list
settings an entry may not share with this one. Such an entry is not offered,
is refused when typed (`"LOCK" is already under "Ask for a code first". Remove it
there first.`), and one stored in both is marked and blocks Save until it is
removed from one. The page checks it; the add-on should still check it itself
(older firmware ignores the key).

`rows`: `id`, `keys` (for example `["allow1","allow2","allow3","allow4"]`) and
`columns`. Each key is one row. A row that is empty shows only as the
"Add" button while a key is free. On load a key's text is split on white
space into the columns, the last column taking the rest. On save the
columns that are not empty are joined with one space, and a row with
nothing in it saves "". So only trailing columns can be `optional`, and
no column but the last can hold a space. A column has `name`, `label`,
`placeholder`, `optional`, `pattern` with `example` (as `pattern` above)
and `convert`. `convert: "pubkey"` takes 64 hex digits or the base64 of 32
bytes (as the Meshtastic app shows it, with or without `=` padding) and
stores lower-case hex.

Checks before Save, shown at the field: the schema's min and max, a string's
length in UTF-8 bytes against `max_len`, no control characters, each
`pattern`. The device checks again and its refusal is shown at its field
when it names the key. Texts for people: say what to do, in one short
sentence.

### The device picker (2026-12-31)

An add-on that talks to one Bluetooth device does not need the person to type
its address, and does not need `ble.scan`: a setting of type `ble_device`
shows a **Find device** button on the add-on's settings page, and the
firmware itself looks for the devices. The add-on only reads the setting.

```json
{"key": "fridge", "type": "ble_device", "label": "Fridge",
 "filter": {"name": "WT-", "uuid": ["1234"]}}
```

- **The value** is a text of 24 characters at most: `""` (nothing picked yet),
  `"aa:bb:cc:dd:ee:ff"` (a public address) or `"aa:bb:cc:dd:ee:ff random"` (a
  random one; ` public` is accepted too). Hex in either case on input, the
  picker writes lower case. `default` is optional and must be a value. `max_len`
  is refused (`setting <key>: a ble_device setting takes no max_len`), so are
  `min` and `max` (`min and max are for numbers`). `settings()` returns the text
  as for a `string`, and `ble.connect(settings()["fridge"], fn)` takes it as it
  is (`ble.connect` above). A stored value that is not valid goes back to the
  default at start, like any setting out of range.
- **The filter** (optional, only on `ble_device`): `name` is a name prefix of 1 to
  15 characters, matched without regard to case against the advertised name (the
  complete or the short one); `uuid` is a text or a list of 1 to 4 service UUIDs
  (16 bit like `"fff0"` or 128 bit), matched against the advertised service
  lists and service data. Both given: both must match. Neither: every device is
  listed (a generic tool). Another member is refused (`setting <key>: its filter takes only name and uuid`), so a typo fails closed. At most 4 `ble_device`
  settings per add-on.
- **The schema** of `addon_<id>` carries `"format":"ble_device"` on it (so the page
  picks its widget from the schema), and `settings_manager` checks a `PUT`:
  `<key>: must be a Bluetooth address like aa:bb:cc:dd:ee:ff, optionally
  followed by random` (its README, "format").
- **The permission `ble.connect:picked`** lets the add-on connect only to the devices
  in its own `ble_device` settings, as applied: any other address is refused with
  `ble.connect refused: this add-on may connect only to the devices picked in its
  settings`. An empty value matches nothing. The manifest must have a `ble_device`
  setting (`the permission ble.connect:picked needs a setting of type
  ble_device`). Everything else is as for `ble.connect`: the manifest's `ble`
  block, `every_s`, the lease. In an update a plain `ble.connect` covers
  `ble.connect:picked`; the reverse is a new permission.

**The search** is the firmware's, not the add-on's. One search at a time for the
whole WiCAN. It works for any installed add-on that has a `ble_device` setting,
running or not, whatever its permissions: the person is choosing, and the
add-on sees nothing of the results (they go to the web page only). It joins the
add-ons' shared scan (one controller scan, the owner `addons`) as one more
request, not as a subscription: it counts nothing toward the 4 add-ons that may
scan and has no queue. **It has the priority** (it is rare, at setup, and a person
is waiting): its request is a continuous passive scan (interval = window = 20 ms,
the shortest `ble_manager` accepts, the controller's duplicate filter off so RSSI
and names keep updating), so the merge (`addon_ble_sp_merge` takes the busiest
request) runs the controller all the time while it lasts; the add-ons that scan
get the same reports and lose nothing. `on_adv()` offers each report to the picker
first. A new `ble.connect` of an add-on is refused while it runs (a central connect
pauses the scan): `ble.connect refused: not now, the settings page is looking for devices
(at most 30 s)`. Links already open stay open. When it ends the controller follows
the add-ons' own merge again.

If a POST gives up after 3 s while `addon_run` is still starting the scan, the
request is marked abandoned and the search ends as soon as the scan is up (pure
rule `addon_pick_req_fate`). A search started by another add-on's page replaces
this one; the page that lost it gets `scanning: false` with the error `another
settings page started a search` and its own key (the page also stops when `key`
is another field's). The search ends when the add-ons stop for sleep, and when
Bluetooth ended the scan (the engine looks at it each pass while it runs, so no
add-on permission is needed for that).

It starts and stops on `addon_run` (where the scan's parameters live), never on
the HTTP task: the route records the request under `ble_mux`, wakes the task and
waits up to 3 s for the answer. The host task's side is one match and one put
into a table of 20 under the same spin lock (bounded, never waits). **It ends**
after 30 s, on `DELETE`, when a new `POST` replaces it, when no `GET` came for 10 s
(the page was closed), when another path ends the shared scan (the error
`Bluetooth ended the scan`) and when Bluetooth goes off. The results of a search
that ended by itself stay for the next `GET`; `DELETE` and a new `POST` clear them.

**The table** keeps up to 20 devices `{addr, addr_type, rssi, name}`: the strongest
RSSI seen, the name once seen (29 characters, printable ASCII; anything else
shows as `?`). When it is full a new device replaces the weakest if it is
stronger. Listed strongest first.

**Passive scan only** (`ble_manager` v1): the picker never sends a scan request, so
a device that gives its name only in a scan response shows as "No name" on the page
and does not match a name filter.

| Route | What |
|---|---|
| `POST /api/addons/<id>/find` | body `{"key": "<setting key>"}`: `202 {"scanning": true, "key": "fridge", "left_s": 30}` |
| `GET /api/addons/<id>/find` | `200 {"scanning": bool, "key": "fridge", "left_s": 12, "error": "...", "devices": [{"addr": "aa:bb:cc:dd:ee:ff", "random": true, "name": "WT-0001", "rssi": -61}]}`; `error` only when the search failed or was ended by Bluetooth; `name` is `""` when none was heard; `random` is true for a random address type. No search, or another add-on's: `{"scanning": false, "devices": []}`. Each GET counts as the page still watching |
| `DELETE /api/addons/<id>/find` | ends it: `200 {"scanning": false}` (another add-on's search is left alone) |

Same sign-in as the other add-on routes. Refusals, as `{"error":"..."}` like the
other routes: `400 id must be 1 to 15 of a-z, 0-9 and _`; `404 no add-on with
this id` (an `invalid` or `removed` add-on too); `400 the request needs a key: the
key of a ble_device setting` (no body, not JSON, no `key`); `400 <key> is not a
ble_device setting of <id>`; `409 Bluetooth is off: turn it on under Settings,
Bluetooth` (Bluetooth off or not in sync yet); `409 add-ons are not running:
nothing can look for devices` (recovery mode, or no add-on ran: answered at once);
`409` with the arbiter's own sentence (the lean memory profile has no scan cache,
another firmware owner holds the scan, ...); `409 the scan did not start in time:
try again`. `ble_manager` exposes only the configured memory profile, not the
applied one, so the picker does not judge it: the arbiter does.

Not in this change: the add-ons that will use it (alpicool, ecoflow, probe move to
`ble_device` in their next versions), an active scan, and the rows that keep their
own scan. The cost is not measured yet: the filters add 332 bytes to each slot's
manifest (PSRAM), the picker's state about 1.4 KB of internal `.bss`.

### Disable and enable (2026-12-24)

A disabled add-on stays installed (its files and its saved settings are
kept) and is not started at boot. The same state is reached three ways:
a user disables it, the engine disables it after repeated crashes, or the
old limit (below) stops it until the next boot.

| Route | Answer |
|---|---|
| `POST /api/addons/<id>/disable` | writes the flag first, then stops it now if it runs (the uninstall's stop path: up to 3 s to queue and 6 s to finish, so 9 s at worst). `200 {"id":"<id>","state":"disabled"}` |
| `POST /api/addons/<id>/enable` | clears the flag. `200 {"id":"<id>","state":"enabled","restart_needed":true}`: add-ons are read at boot, so it starts after a restart (it is not started live: the registrations are init-time) |
| `GET /api/addons` | `name` (2026-12-30: the manifest's `name`, else the id); `restartable` (2026-12-29: `POST .../restart` would restart it); state `disabled` plus `"disabled_by":"user"\|"crashes"`; state `enabled` (enabled again, waits for the restart); its `version`, `crashes`, `reason` and `detail` (the last crash) stay |

Both are idempotent (disabling a disabled add-on, enabling an enabled one:
`200`). The refusals, word for word (a JSON `{"error": ...}`):
- `400` `id must be 1 to 15 of a-z, 0-9 and _`; `404` `no add-on with this id`; `404` `no such route` for any other path under `/api/addons/`;
- `409` `the add-on is uninstalled: it is gone after the next restart` (state `removed`);
- `409` `another add-on is being uninstalled, disabled or restarted: try again`;
- `409` `the add-on was refused at start, so there is nothing to disable` (state `invalid`; disable only);
- `409` `the add-on is being disabled: try again` (enable only, and only in the instant the engine's own auto disable is under way; a user's disable that is running is the `another add-on ...` 409 above);
- `500` `the add-on did not stop in time, but it stays off after a restart` (the flag is written before the stop, so a stop that took over 9 s leaves the add-on off after a restart); `500` `the disabled flag could not be saved, so the add-on was not disabled: try again` (nothing was stopped; an add-on the engine had already stopped until restart stays so); `500` `the add-on could not be asked to stop, so it was not disabled: try again` (the stop was never queued: this call's flag is deleted again and the previous state restored); `500` `the add-on's disabled flag could not be removed`.

**Where the flag lives.** A small file in the add-on's own folder,
`/data/addons/<id>/disabled`, five lines: `by=user|crashes`,
`crashes=<n>`, `streak=<n>`, `reason=<name>`, `detail=<text>` (the last crash, so the
page can still say why after a restart; `crashes` is the add-on's crash count since boot and `streak` the crashes in a
row that tripped an auto disable, each taken up again at boot in its own
field; a flag written before `streak` existed holds the streak in `crashes`). Why a file and not a
key of a settings section: it goes with the folder on an uninstall and a
reinstall starts clean (no list to keep in step with the folders, no
section that `leftover_settings` would have to know), and it is read at
the one place the folder is read, the boot. A file that is empty or
damaged still means off, by the user.

**A disabled add-on at boot** is not started, and only its settings are
registered: they stay readable and editable (`/api/settings/addon_<id>`;
`DELETE /api/addons/<id>/settings` is `409` for any installed add-on). Its
id and the names of its statuses stay reserved: an add-on that loads after it
and claims one is refused as for any taken name (a disabled add-on that loads
after a claimant is refused instead). Its statuses, events, actions and values are
not registered, so a rule that names one finds nothing and loads off with the same W line as
for an add-on that is not installed (event_manager: `unknown action`).
`GET /api/addons` lists it after a boot with its `settings` name and no
statuses, actions or values. A disable of a running add-on does not
unregister anything until the next restart (the registrations are
init-time): it keeps listing them, its statuses go false and its actions
are refused, as for a crashed one. Disable also takes an add-on held by
recovery mode (state `skipped`).

An add-on refused at load that still has a flag file lists
`"disabled_flag":true`, and the page then offers Enable, which clears the
flag. The flag is not cleared by itself: a manifest fixed later would
otherwise start an add-on the user had turned off.

**Crashes.** The setting `auto_disable_crashes` (below, default 3): that
many crashes **in a row** disable an add-on for good, with the flag (written
before the state changes), `reason` and `detail` of the last crash, an
`addon.stopped` event, and a record in the security log. `disabled_by` is
`crashes` and `crashes_in_a_row` says how many tripped it. A crash 10
minutes or more after the one before starts the count again at 1 (the
add-on ran that long without one); the count is in memory, so a restart
starts it again, and the flag is what lasts. With a limit above 0 this
**replaces** the old limit (the third crash within 10 minutes stops it until
the next boot), so every limit from 1 to 20 is reached and a crash loop
still ends at the limit; the restart 10 s after each crash stays. With `0`
the engine never disables, and only the old limit acts: state `disabled`,
`disabled_by` `restart` (the page says "Stopped after crashes; back after
a restart"), no flag. An enable while a disable is being made is refused
(`409`).

**Recovery mode and the auto disable do not fight.** Recovery mode
(`restart_tracker`) holds **every** add-on after the device itself
restarted too often: state `skipped`, reason `recovery`, nothing is
started, and it ends when a user clears it. The auto disable acts on one
add-on whose VM keeps failing while the device stays up. While recovery
holds, nothing runs, so nothing crashes and nothing is counted; when it is
cleared, an add-on the engine disabled stays disabled until a user enables
it. A held add-on keeps its own state name (`skipped`), so the two read
differently in the list. The hold is not removed.

**Security log** (change class, event `addon_state`, detail `<id> <what>`):
`disabled`, `enabled` (both over `http`), `auto_disabled` (`device`) and
`uninstalled` (`http`; the uninstall had no record of its own before).
Failures are recorded too, in words of at most 15 characters so the longest
id still fits the 31 of a detail: `partly removed` (an uninstall that removed
files or stopped the add-on but could not remove all its files or its
settings), `disable unsaved` (the flag could not be written; nothing was
stopped) and `auto unsaved` (the engine's disable, flag not written: off
until the next boot). Only an enable or a disable that changed something is
recorded.

**A settings change on a running add-on takes effect when the add-on starts
again**, by `POST /api/addons/<id>/restart` (below) or a restart of the WiCAN: a
`PUT /api/settings/addon_<id>` is saved at once and answers
`pending_reboot:true`; the add-on keeps the values it started with.

### Restarting one add-on (2026-12-29)

`POST /api/addons/<id>/restart` (same sign-in as the disable and enable
routes) stops the add-on's VM, gives back its serial port, Bluetooth scan,
published values and store, reads its settings section `addon_<id>` again
from settings_manager, and starts it again, on the `addon_run` task, with
the same handshake and waits as an uninstall or a disable. The crash
counters are not changed, and a crash restart that was waiting (10 s) is
cleared. settings_manager still applies settings only at boot (Coding
Standard 4.2: `on_apply` runs once, and there is no new hook): an add-on's
own start is that add-on's boot, so the restart reads its section itself; if they cannot
be read it keeps the ones it had, with one W line. It restarts when the
state is `running`, `crashed` (also while it waits for its crash restart)
or `stopped` (not a stop for sleep, not a replaced folder).

| Status | Answer |
|---|---|
| `200` | `{"id":"<id>","state":"<state after>","restart_needed":false}` |
| `400` | `id must be 1 to 15 of a-z, 0-9 and _` |
| `404` | `no add-on with this id` |
| `409` | `the add-on is turned off: turn it on with Enable on the Add-ons page, then restart the WiCAN` (disabled by the user, by crashes, or the stop until the next boot) |
| `409` | `the add-on is uninstalled: it is gone after the next restart` |
| `409` | `the add-on was updated: restart the WiCAN to start the new version` |
| `409` | `the add-on was not started at boot: restart the WiCAN` (`invalid`, `loaded`, `skipped`, `enabled`, or no `addon_run` task) |
| `409` | `the add-ons are stopped because the WiCAN is going to sleep: try again after it wakes up` (also while a stop for sleep is waiting: nothing is started) |
| `409` | `another add-on is being uninstalled, disabled or restarted: try again` (a change is under way) |
| `500` | `the add-on did not restart in time: try again`; `the add-on could not be asked to restart: try again` (never queued) |
| `500` | `the add-on was stopped but did not start again (<detail>): restart the WiCAN to start it` (it was stopped and is not running: parked on a replaced folder, refused at its load, or crashed in its main run; the slot's detail, its state word when there is none) |

The state is looked at again on `addon_run` before anything stops: a state
that changed after the HTTP check, or a stop for sleep that waits, answers
`409` with its sentence and does nothing. The outcome is read after the
start: only an add-on that is `running` has restarted. Then the security log
word is `restarted` (over `http`) and the I line is `<id> restarted by
request (settings read again)`; otherwise the answer is the `500` above, one
W line `<id>: restart by request: it did not start again (<detail>)`, and the
record `restart failed`. A stop for sleep asked for after the add-on was
stopped skips the start (state `stopped`, reason sleep; the answer is then a
`500` with the sleep sentence above). If `addon_run` never finishes a message (a
binding blocked for good), uninstall, disable, install and restart answer
the busy `409` until the device restarts. A request that timed out leaves the engine busy until its message is
done (`addon_run` clears the flag, not the HTTP side), so the next one gets
the busy `409` and a late finish is never taken for its answer. A disable
asked while a restart is under way gets the same busy `409`, before it
changes anything. The pure check is `addon_restart_core.c`.

`GET /api/addons` carries `restartable` (bool) for each add-on: the same
check as above, computed on the state read for the list (false when the
engine has no task or a stop for sleep is waiting). The Add-ons page shows
Restart, and the settings page its post-save offer, only when it is true.

**Limit:** after such a restart, `GET /api/settings` still reports
`pending_reboot:true` for `addon_<id>`. That is expected: the flag compares
with the settings at boot. The add-on does run with the saved values, and
the Add-ons page ignores the flag for add-on sections.

### Installing a package (.wca), 2026-12-29

An add-on ships as one file, `<id>-<version>.wca`, and the Add-ons page
has an **Install add-on** button. The device checks the whole package
before it touches the add-on's folder, and swaps the new folder in with one
rename, so a bad or cut-off upload never leaves a half-installed add-on.
Generic and default-deny: only the file kinds an add-on is made of, in one
flat folder. The reader is `addon_wca_core.c` (pure, host tested), the
HTTP route `addon_install_http.c`, the flow `addon_install.c` (split 2026-12-30), a package in memory `addon_install_buffer.c`.

**The format.** An uncompressed POSIX ustar tar archive (also GNU
`ustar  `); the add-on's files sit at the top level, with no folder.

- Entries are 512-byte headers, each followed by its data padded to 512.
  The end is two zero blocks; an end without them is accepted when the body
  ends exactly after the last file's padding. After the two zero blocks
  every further byte must be zero (tar pads an archive to a 10240-byte
  record) and is ignored; a non-zero byte there, or one zero block with
  nothing after it, is refused.
- `magic` must be `ustar\0` (version `00`) or GNU `ustar  \0`, and the
  checksum must match (the header's bytes with the checksum field counted
  as spaces); `size` is octal.
- `typeflag` must be `0` or NUL (a regular file); every other type is
  refused (folders, links, pax `x`/`g`, GNU `L`/`K`). The `prefix` field
  must be empty; a leading `./` of a name is stripped, any other `/` and
  `..` are refused.
- Allowed names: `manifest.json`, `ui.json`, and a `.be` file (1 to 31
  characters of `a-z 0-9 _ . -`, not starting with `.`, ending in `.be`).
  Everything else is refused, which keeps out `kv.json`, `disabled` and
  anything else the device writes.
- `manifest.json` must be the first entry; a name may appear once; at most
  32 files; `manifest.json` at most `ADDON_MANIFEST_MAX` (4 KB); `ui.json`
  at most the setting `ui_max_kb`; all `.be` files together at most
  `ADDON_SRC_MAX` (96 KB); the manifest's `main` file must be in the
  package.
- The manifest's `firmware` is checked: empty or absent is fine. Two forms are
  understood. `>=X.Y.Z` (whole numbers) is compared with the leading `X.Y.Z` of
  the running version (`6.0.0` for `6.0.0-beta.1924`, so a beta of X.Y.Z
  passes). **2026-12-30:** `>=X.Y.Z-alfa.N` and `>=X.Y.Z-beta.N` (N a whole
  number of 1 to 6 digits) are compared in fw_update's strict order: the numbers
  first, a pre-release below its release, alfa below beta, N as a number. So
  `>=6.0.0-beta.1929` passes on `6.0.0-beta.1929`, `6.0.0-beta.1930`,
  `6.0.0` and `6.1.0-alfa.1`, and is refused (the `needs firmware` sentence
  below) on `6.0.0-beta.1928`, `6.0.0-alfa.99999` and `5.9.9`. Any other form
  (`-beta` without N, `-rc.1`, `-alpha.1`, a tail) is refused with the
  unchanged `the manifest's firmware must be empty or >=X.Y.Z`. A firmware that
  predates 2026-12-30 refuses a package with a pre-release form (it only knows
  the plain form): safe. The release list's `min_fw` is written from this
  field. The check is `addon_wca_check.c` (pure).

Make one by hand, `manifest.json` first:

```
tar --format=ustar -cf hello-1.0.0.wca manifest.json ui.json main.be
```

**The route.** `POST /api/addons/install`, the body the package as
`application/octet-stream`, the same sign-in as the other add-on write
routes. `/api/addons/install` is a route of its own, so an add-on cannot
have the id `install` (refused: `manifest.json: the id install is
reserved`).

| Status | When |
|---|---|
| `200` | `{"installed":"<id>","version":"<v>","name":"<name>","upgrade":true\|false,"from":"<the version that runs now, else the folder's, or empty>","settings":"kept"\|"new","restart_needed":true}`; `settings` is `kept` when a section `addon_<id>` exists already (a leftover or the live one) |
| `411` | `the package's size is needed (Content-Length)` |
| `413` | `the package is larger than 200 KB` (`ADDON_WCA_MAX` = 96 KB + 64 KB + 4 KB + 33 x 512 + 1 KB + 32 x 511 (the data padding of up to 32 files), rounded up to a whole tar record of 10240 bytes: 204800 bytes, 200 KB). The 411, 413 and early 409 answers are sent before any body is read and the handler returns `ESP_FAIL`: esp_http_server then closes the socket instead of reading the rest of the body (with `ESP_OK` it reads and discards it first) |
| `409` | `another add-on is being installed`; `the add-ons' files are in use (an add-on is starting or being changed): try again in a few seconds` (an uninstall, a disable, a kv.json write or an add-on's start holds the folder lock: the install tries for 5 s); `8 add-ons are installed already: the most this firmware runs` (a new id, with `ADDON_MAX` folders there) |
| `400` | the package's refusals below, and `manifest.json: ` + the manifest's own sentence (the manifest section above) |
| `500` | `the add-on's files could not be written: try again`; `the add-on's own files could not be kept: nothing was changed`; `the add-on could not be put in place: nothing was changed` (said only when the old folder is back in place); `the add-on's folder could not be put back: restart the WiCAN to restore it` (the second rename failed and so did the put-back; boot recovery restores it) |

A receive timeout or a closed socket answers nothing, and cleans up. The
refusals of the package, word for word (400):

- `the package is not a .wca file (a tar archive in ustar format)`
- `the package holds something other than plain files (folders, links and extended headers are not allowed)`
- `the package's files must sit at its top level, without folders`
- `the package holds a file an add-on cannot have: <name> (allowed: manifest.json, ui.json and .be files)` (the name cut to 31 characters, anything outside printable ASCII shown as `?`)
- `manifest.json must be the first file of the package`
- `the package holds <name> twice`
- `the package holds more than 32 files`
- `manifest.json is larger than 4 KB`
- `ui.json is larger than the setting ui_max_kb (section addons) allows`
- `the add-on's .be files together are larger than 96 KB`
- `the package ends in the middle of a file`
- `the package has no <main> (the manifest's main file)`
- `this add-on needs firmware <want>; this unit runs <running>`
- `the manifest's firmware must be empty or >=X.Y.Z`

**How it works.** One install at a time. `/data/addons/.inst` is removed if
it exists (an earlier failure) and created; the body is read in chunks of
1 KB or less into the reader, and each file is written to `.inst/<name>`
as it ends. At the manifest's end it is parsed (a refusal is the 400 above)
and its firmware checked, before any other file is written. After the end:
the main file must be there; for a new id, the add-on folders are counted
(the 409); the old version is read from the old folder's manifest.

**Upgrade rule.** When the id's folder exists, every file of the old
folder that is not a package kind (`manifest.json`, `ui.json`, `*.be`) is
copied into `.inst` first: `kv.json`, the `disabled` flag file and anything
the add-on wrote stay. Subfolders are not copied. A copy that fails is a
`500` and nothing is changed. The saved settings section is not touched.

**The swap and boot recovery.** An upgrade is `rename(<id>, .old_<id>)`,
`rename(.inst, <id>)`; if the second fails, `rename(.old_<id>, <id>)` puts
the old folder back and the answer is `500 ... nothing was changed`; if that
fails too the answer is `500 the add-on's folder could not be put back:
restart the WiCAN to restore it` (boot recovery does it). After a good
swap `.old_<id>/manifest.json` is deleted first, then the tree. A new
add-on is `rename(.inst, <id>)`. Every refusal or receive error removes
`.inst`. At boot, before the folder scan (`addon_install_recover()`, in
`addon_install_recover.c`), for every entry `.old_<id>` whose `<id>` passes
the id rule: when `.old_<id>/manifest.json` exists and `<id>` is missing,
the swap was cut between its two renames and `.old_<id>` is renamed back
(whatever its manifest holds: it is not parsed). 2026-12-29: the same when `<id>`
is there but has no `manifest.json` (after a failed put-back, a `kv.json` or a
`disabled` flag written into the emptied folder would otherwise make the old
folder look like a leftover): the `<id>` tree is removed, `.old_<id>` renamed
back, one W line says so. The decision is the pure `addon_recover_action()`
(`<id>` exists, `<id>` has a manifest, `.old_<id>` has one: restore, replace or
discard). Otherwise it is removed,
manifest first (a removal cut short cannot come back as an add-on).
To avoid that write in the first place, `addon_kv_flush()`/`addon_kv_close()` and
`addon_off_save()` do nothing when `<id>/manifest.json` is missing (checked under
the folder lock, one W line per slot: `<id>: its folder has no manifest.json:
nothing is written into it`).
`.inst` is always removed. The folder scan skips names that start with `.`
without a word, and a folder named `install` (the route's id) with one W
line: `folder install skipped: install is reserved for the install route`.

**The folder lock (2026-12-29).** One recursive mutex, created at init
(`addon_folder_lock()`, `addon_folder_trylock()`, `addon_folder_unlock()`
in `addon_disable.h`), is taken by every writer of `/data/addons/<id>/`:
the install's kept-files copy and renames, the uninstall's removal of the
folder, the disable and enable flag writes and deletes, the crash
auto-disable's flag write, and the `kv.json` flush. HTTP handlers use the
trylock and answer `409` (the disable, enable and uninstall routes:
`the add-ons' files are in use (an add-on is starting or being changed): try
again in a few seconds`; the install tries 50 times, 100 ms apart, then the
same sentence); the `addon_run` task
(the `kv.json` flush, the auto-disable, and an add-on's whole start: the
replaced check and the file reads, so up to about 2.5 s of the add-on's code)
takes it blocking. It is never held across an HTTP body, and never while
waiting for the `addon_run` task: the uninstall looks at it, stops the
add-on (which writes its `kv.json` under the lock on that task), and takes
it again for the removal; the disable takes it around the flag's write and
releases it before the stop. So no holder waits for the task, and the task
waits only for a holder's file operation. `load()` takes it around its
replaced check and its read.

**A running add-on with the same id** keeps running its old code until the
restart: its files are replaced underneath it and the VM already holds its
source. Its own `kv.json` writes go to the new folder. The new version
starts after a restart (`restart_needed:true`). A `load("x.be")` in that VM
raises `io_error` `updated: restart the WiCAN to load new files` (2026-12-29) instead
of reading the new folder: the slot is marked `replaced` and `load()` looks at
the mark under `addon_lock`.

**A replaced slot is not restarted (2026-12-29).** After a good upgrade swap the slot of
that id (running, crashed, stopped, disabled; not removed) is marked `replaced`
with the new version (under `addon_lock`). A running one runs on. If it stops or
crashes, or a crash restart falls due, it is not started on the new files: the
state is `stopped`, the detail `updated to <version>: restart the WiCAN to start
it`, no restart planned, no crash counted and no `disabled` flag written. The mark
is not kept: after the restart the slot is read fresh. The mark is set inside the
install's folder lock, right after the swap, and the restart and boot starts take
the same (recursive, blocking) lock around the replaced check and the start's file
reads (`start_unless_replaced`), so a swap cannot land between the two.

**An unfinished earlier update (2026-12-29).** An install over an add-on whose
`.old_<id>` is still there (a failed put-back or a failed discard) is refused with
`409` `an earlier update of <id> is not finished: restart the WiCAN, then try again`;
boot recovery settles the `.old_<id>`. `addon_install_discard()` now returns true
when the folder is gone afterwards; the uninstall answers `500` `the earlier copy of
<id> could not be removed: restart the WiCAN and try again` when it is not, and
does not delete `<id>`.

**Install and uninstall do not interleave (2026-12-29).** The uninstall answers
`409` `another add-on is being uninstalled, disabled or restarted: try again` while an install
runs (`addon_install_busy()`), looked at before the add-on is stopped and again
under the folder lock for the removal (that second `409` reads `<id> was stopped,
but an install is running: try the uninstall again when it is done`). It also removes an upgrade's `.old_<id>`
(so a boot does not bring the add-on back). The install's count of add-on folders
skips a folder named `install`, as the scan does.

**Logging.** A security-log record (`addon_state`, over `http`):
`<id> installed <version>` or `<id> upgraded <version>` (cut to the 31
characters of a detail); and one line, `<id> <version> installed (upgrade
from <old>|new): starts after a restart`.

**The page.** The **Install add-on** button opens a file picker for
`.wca`; a confirm (`Install <file>?`) leads to the POST with
"Installing..." on the button; success shows `<name> <version> installed`
or `<name> updated from <from> to <version>` with Later and Restart now;
a refusal is a banner with the sentence.

### Install from a buffer, permissions API (2026-12-30, add-on update checker, phase 0)

The route's flow no longer cares where the bytes come from. `addon_install.c`
holds the flow (staging in `.inst`, the ustar reader, `place()`, the swap, the
`.old_<id>` rules, the audit record); `addon_install_http.c` is the HTTP side
(the `411`, `413` and early `409` answers, `httpd_req_recv`, the JSON answer);
`addon_install_buffer.c` is the new source. `POST /api/addons/install` answers as
before, status for status and sentence for sentence.

```c
typedef struct { const char *want_id; const char *want_version;
                 const addon_perms_t *want_perms;  /* NULL: no check */
                 const char *who;
                 bool by_device;        /* logged via the device, not HTTP */
                 const char *want_from; /* NULL: no check; else the version the
                                           folder holds now, "" none */ } addon_install_opts_t;
typedef struct { int status; char error[192]; char id[16]; char version[16];
                 char name[32]; char from[16]; bool upgrade;
                 bool settings_kept; } addon_install_result_t;
esp_err_t addon_manager_install_buffer(const uint8_t *pkg, size_t len,
            const addon_install_opts_t *o, addon_install_result_t *r);
size_t addon_manager_package_max(void);          /* 204800 */
```

- Returns `ESP_OK` (installed, `r->status` 200, `r->id`, `r->version`, `r->name`,
  `r->from` and the two flags filled), `ESP_FAIL` (refused: `r->status` and
  `r->error`), or `ESP_ERR_INVALID_ARG` (a NULL `pkg` or `r`). It blocks for the
  writes: a task of the caller's own, never the HTTP server's.
- The same refusals as the route: `413 the package is larger than 200 KB` over
  `addon_manager_package_max()`, `409 the add-ons' files are in use...` while an
  uninstall or disable runs, `409 another add-on is being installed`,
  `409` with 8 add-ons, `409` while an `.old_<id>` is left, the package's own
  `400`s (the empty package is the `not a .wca file` one).
- `want_id`, `want_version` and `want_perms` are checked as soon as
  `manifest.json` is read and parsed, before any other file of the package is
  written (and before the reserved-id and firmware checks): `400 the package is
  <id> <version>, the release list says <id> <version>` (a name left NULL is not
  compared and shows the package's own) and `400 the package asks for other
  permissions than the release list says` (the two sets must be equal as grants,
  see below; the id and version are judged first). The check is
  `addon_wca_want_check()` in `addon_wca_check.c` (pure).
- `want_from` (2026-12-30, review of the add-on update checker): when set, the
  version the add-on's folder holds is compared with it under the folder lock,
  just before the swap; another version (or none, or one where none was) refuses
  with `409 the add-on changed while the update was fetched (it was X, it is now
  Y)` and nothing is overwritten (`addon_wca_from_check()`, pure). `by_device`
  writes the audit record via the device instead of via HTTP (the update job is
  not a request); the HTTP route leaves it false.
- The security-log record is the route's (`<id> installed|upgraded <version>`,
  over `http`); its actor is `o->who` ("" for NULL). The route passes the peer's
  address as before.
- A restart still starts the new code; a running add-on keeps its old VM.

**Permissions API** (`addon_perm_core.c`, pure; one table, `addon_perm.c`'s):

- `addon_manager_perms_parse(names, n, out, why, cap)` reads names with the
  manifest's rules and sentences: `permission "<name>" is not known`,
  `permissions: a name is not known` (32 characters or more),
  `permissions must be a list of names` (an empty or NULL name),
  `permissions: 4 serial:VID:PID names at most`, `permissions has too many
  names` (more than 255). `ESP_ERR_INVALID_ARG` with the sentence in `why`; `out`
  is empty then.
- `addon_manager_perms_added(old, neu, names_out, cap)` returns how many
  permissions `neu` has that `old` does not cover and writes their manifest
  spellings, comma separated without spaces, in the order of `GET /api/addons`
  (`serial`, the `serial:VID:PID` names, then the table's order), cut at a
  name; `names_out` may be NULL and `old` may be NULL (nothing granted).
  Implications: `ble.scan` and `ble.connect` include `ble.state` (a new
  `ble.state` next to `ble.scan` is not named twice); a plain `serial` covers
  every `serial:VID:PID`, a `serial:VID:PID` does not cover `serial`;
  `ble.connect` does not include `ble.scan`.
- `addon_manager_firmware_ok(min_fw, running)` (2026-12-30) is the install's `firmware` rule for a release list's bare `min_fw`:
  it puts `>=` in front and asks the same check, so the device judges an offer and an install alike. A bare
  `X.Y.Z` accepts any build of X.Y.Z (its betas too), a named pre-release uses the strict order (alfa below
  beta below the release, N by number); NULL or empty is true, a `min_fw` outside the grammar is false, an
  unparsable `running` counts as 0.0.0.
## Dependencies

`PRIV_REQUIRES berry event_manager settings_manager ext_manager
filesystem external_storage http_server_manager log_manager esp_timer esp_http_server
rtc_manager security_log mbedtls usb_acm_cli restart_tracker esp_app_format ble_manager usb_eth_host` (usb_eth_host for the attached device's snapshot behind `usb.devices()`, 2026-12-31; ble_manager for
the Bluetooth bindings: the scan arbiter and the link state, 2026-12-28, and the central for `ble.connect`, 2026-12-30; the
the dependency is unconditional: a build without Bluetooth gets ble_manager's `ble_manager_off.c`, whose scan answers `Bluetooth is not in this build`; rtc_manager,
security_log and mbedtls for the helpers: `clock()`, `audit()`,
`sha256()`, and the `crypto` module's AES and ECP (2026-12-31); usb_acm_cli for the serial port's claim; external_storage for
`external_storage_is_mounted()`, the `sd` permission's card check; esp_app_format for the running version in the `.wca` firmware check, 2026-12-29).
Its phases come from ext_manager, so it needs every component's init
before it (event_manager's registries hold the firmware's entries, the
HTTP server, the filesystem mounted) and the settings apply pass after
it; main provides that order.

Upstream hooks it uses, new with it: `berry_port_set_heap_hook()` (the
berry component), `event_manager_source_declared()`,
`event_manager_room()` and `event_manager_name_used()`, ext_manager's
`WICAN_EXTENSION` and its two late phases (`init_late` after every
component's init since 2026-12-17). `BE_VM_OBSERVABILITY_SAMPLING` is 13
(it was 20; script_engine sets no hook and runs as before).

## Settings

The engine has one (2026-12-24), in the section `addons` (not
`addon_manager`: a section named `addon_<word>` is taken for the saved
settings of an add-on called `<word>`, and would be listed as a leftover):

| Key | Type | Default | What |
|---|---|---|---|
| `auto_disable_crashes` | int 0 to 20 | 3 | crashes in a row after which the engine disables an add-on for good; `0` = never (then only the old limit of three crashes in 10 minutes acts, until the next boot; above 0 this setting replaces it). A change is applied at the next boot, like every section |

An add-on with `settings` in its manifest gets a descriptor of its own,
`addon_<id>` (above). A change to it while the add-on runs is saved at once
and takes effect after a restart (`PUT` answers `pending_reboot:true`).

## Memory footprint

Measured 2026-12-16 from the WiCAN PRO image (ESP-IDF 6.1,
`idf.py size-components`), against the same tree without the engine:

| What | Where | Size |
|---|---|---|
| the task's TCB, the inbox's and the semaphore's FreeRTOS objects, the spinlock | internal `.bss` / `.data` | 552 B (measured; the whole image: +560 B) |
| the task's stack (16 KB), the slots, the timer wheel (128), the key pool (128), the manifest buffer, the inbox's storage | PSRAM `.bss` | 29,466 B (measured) |
| code and constants | flash | 11,386 B + 210 B (measured; the image grows 18,688 B with ext_manager's table and the hooks) |
| an add-on's VM | PSRAM heap | its cap at most; an empty VM is about 2.4 KB (host, 32-bit) |
| the main file while it compiles | PSRAM heap | its size, freed after the compile |
| task stacks | 1 x 16 KB | PSRAM |

**With the hooks** (Phase 3, measured 2026-12-17 the same way, against
the Phase 2 tree): internal RAM unchanged (552 B; the image's DIRAM total
the same); PSRAM `.bss` 29,530 B to 88,987 B (+59,457 B: the manifests'
hook declarations and the caches in the 8 slots, about 6 KB each with
the 1 KB of string defaults, the action queue of 16 at about 590 B each,
the settings field tables); code 11,501 B to 23,187 B, constants 210 B to
370 B; the image grows 15,168 B (event_manager's two functions
included). A string setting's text is PSRAM heap, `max_len` + 1 bytes,
allocated at init for an add-on that declares one.

The engine never touches the flash from its PSRAM stack: every file goes
through `filesystem_*`, which hands the work to the `flash_jobs` worker.

## Tests

`host_test/` (300 tests, under AddressSanitizer and
UndefinedBehaviorSanitizer since 2026-12-18): the manifest (every key, the defaults, unknown
keys skipped at any depth, escapes, each refusal with its sentence,
malformed JSON, the 4 KB and depth limits), the permissions (every
name, `serial:VID:PID` and its malformed spellings, a name given twice,
unknown names refused, default deny, the names as listed), the helpers
(each CRC against its catalogue check value and chained, a Modbus RTU
frame, the constant-time compare, the audit rate and its detail; the
wire format: varints at their edges and cut anywhere, each wire type, a
nested message, every refusal, the writers read back, and a fuzz: four
vectors made with the writers read at every offset and cut at every
length, 400 mutations of each, 4,000 random buffers, fixed-seed
xorshift, each field checked to lie inside the range asked for), what
`value()` makes of a value's text (JSON's numbers only, 64-bit ints, the
texts that stay texts) and an add-on's own value space, the store (each
kind of value read back, a whole real kept a real, escapes, one of each
key, keys in order, removal, every refusal leaving the store whole, the
4 KB and 64-key limits, a kv.json made canonical with the last of a
repeated key, malformed files refused), the serial stream buffer (one delivery a
segment with its flags on the first byte, the loss told with the next
segment, a quiet line's marker once, the arrival time of a burst after
the reader took everything, a delivery split at its size, a full buffer
and a full segment ring with the losses held back and told later, and a
fuzz: 30,000 random puts and reads over 6 seeds, random chunk sizes,
gaps, markers and read sizes, in which every byte kept comes out once and
in order, every gap lands on its byte and nowhere else, and every loss is
told once, and the same on two threads at once: 3 MB in random chunks,
every byte kept or told lost, no delivery torn), the write rate, the names (ids, file names,
event names, states, reasons), the PSRAM meter (the VM's creation never
refused, the cap, the peak, never below 0), the CPU window (the two
classes, a burst judged before the window ends, the reported duty; a
call's own time with other tasks' time and waits past the credit, and the
deadline's grace and its cap, none for a main file), the
crash limit (three in 10 minutes, spread out), the event-key pool
(shared keys, each add-on's 16), the emit rate, the timer wheel (order
and ties, the periodic beat with no catch-up burst, cancel by its owner
only, the per-add-on and total limits, ids past a wrap), and the hooks:
the manifest's hook keys (every key read, empty lists, each list's
limit, every refusal with its sentence, each sentence within the 63
characters of an add-on's detail, long strings and their defaults'
room), what fits (each registry's sentence, the room the smaller of the
registry's and the engine's), the names (`<id>.<name>`, status ids, a
value's index from its full name), the value cache as a reader sees it
(missing, each type, cut to the reader's room, cleared), a rule's `with`
as the handler's arguments (types, what is left out, at most 8), and
since 2026-12-28 their texts (`test_hooks_text.c`: 200 bytes whole, 300 cut to 255, a cut that
would split a 2- or 3-byte character stopping before it, two 255-byte texts
filling the pool so a third is left out, 255 + 200 leaving 54 bytes for a
third, an empty text taking its NUL, a pool of no room, numbers and bools
alongside), the settings' defaults and their text block, the
settings' JSON at worst against a save's body (five strings of 600 fit,
six are refused), the action queue (an entry claimed and still filled is
not taken, the wake asked by the oldest's commit, one taken at a time
and freed once copied, full, the wrap) and a run as the rules see it
(`addon_hstate_t`): an action while the add-on does not run refused and
not counted, without its handler or with the queue full dropped and
counted, queued for this run and taken with its arguments, dropped and
counted without a VM; a stop: the statuses that were on named for their
edges and all false, the values missing, the handlers forgotten, the run
moved on, a new action refused, and the one queued before the stop
dropped and counted when taken, even after the next start; and an
add-on's part of `GET /api/addons` (`addon_http_json.c`): whole when it
fits, else without its hooks and flagged `hooks_omitted`, the answer's
head and the parts before it kept, valid JSON each time.

The settings page's route (2026-12-28, `test_uninstall.c`, 2 tests): the
`/ui` tail of `/api/addons/<id>` (with a query; `uix`, `ui/`, `ui/more`
and `UI` are no route; `/settings` still parses) and the verdict of
`GET /api/addons/<id>/ui` (a file of 2600 bytes, of 0 and of exactly 16384
is sent; 16385 is `413`, a missing file `404`, a missing folder `404`, and
a missing folder wins over a stale size, each with its exact sentence).

The `logger` and `sd` rules (2026-12-18, `test_logsd.c`, 8 tests in all
with the permission names): the logger name rule (1 to 31 of `a-z 0-9 _`,
31 and 32 characters, case, `-`, `.`, space, non-ASCII, empty), the name
table (16 names, a name written again is no new one, the 17th refused and
not remembered, no write counted for it), the write rate (20 a 10 s
window, the 21st refused, a refusal for the rate takes no name, a new
window after 10 s, a clock that goes back, a window starting at 0), the
reason words; the sd file name rule (the 31-character edge, `.hidden`,
`.`, `..`, `../x`, `/`, `\`, space, `:`, the `.tmp` suffix and `.tmpx`),
what a write is admitted for (the 16384-byte call, the card's 64 MB
edge, the 32nd and 33rd file and a file that is there, the quota exactly
full and one byte over, a replace counting its old size out, an append,
the order of the refusals, the 64 MB quota), the accounting (new file,
growth, shrink, removal, never below zero, the file count at 255, free
bytes over the quota), the manifest's `sd_kb` (default 1024, 1 and 65536
accepted, each of 0, 65537, -5, 1.5, a text, a bool, null, 1e999 and a
list refused with the exact sentence `sd_kb must be a whole number from
1 to 65536`), the two permission names (listed, near misses refused) and
`logger_dropped` in an add-on's part of `GET /api/addons`.

Settings on install and uninstall (2026-12-18, `test_uninstall.c`, 8
tests): the route (`/api/addons/<id>`, with `/settings`, with a query, an
id of 20 characters still parsed so `addon_id_ok()` answers it, and each
path that is no route: none, empty id, a trailing slash, `settingsx`,
another word, a longer path, an id past the buffer); the query
(`keep`, `delete`, among other parameters, the first `settings=` counting
even when it is wrong, and the refusals: missing, `settings`, `settings=`,
`Keep`, `keeps`, `kee`, `yes`, `settingsx=`, `xsettings=`, `keep=delete`,
NULL, each with the exact sentence); the sentences and the new state name
`removed`; the leftover pick (a folder explains a section, `addon_`
alone, `addon_BAD`, a 16-character id, `addonx_c` and a folder of a
similar name do not, the limit, none, no folders); and the check of a
stored section against the manifest (clean data untouched with the bounds
themselves and a text of exactly `max_len`, a missing key not added, an
object that is not an object left to the schema; undeclared keys dropped,
the names case sensitive; each of `0`, `3601`, `-5`, `2.5`, a text, a bool,
null, a list and `1e999` for an int with the exact sentence, a number for
a bool, a text of 9 bytes for 8, a number for a text; one bad value among
good ones leaves the good ones). settings_manager's own host suite has 7
tests for `on_stored` and the stored list and remove (75 in all).

Disable and enable (2026-12-24, `test_disable.c` and `test_disable_more.c`, 22 tests): the crash
streak (trips at the limit: 3, 1 and the top of the range, 20; a gap of
10 minutes without a crash starts the count again, one millisecond short
of it does not, crashes spread wider never reach 3; `0` never trips and the
counter holds at 255; and the old limit beside it: both trip together in
a quick loop, only the old one with the new off, only the new one when the
crashes are 6 minutes apart); the flag file's text (written and read back
for `crashes` and `user`, the longest detail with a newline and a tab in
it as one line, a buffer too small gets nothing); what a boot makes of a
flag (a saved one, CRLF lines and a missing count, an empty file, a file
that is not ours, `by=other`, a count of 999999 held at 65535, an unknown
reason, a detail too long for a slot skipped); the reason names both ways;
the plan of a disable (a running and a crashed add-on are stopped, the idle
states only get the flag, a disabled one with its flag is a no-op, one the
engine stopped until the next boot is made lasting) and of an enable (a
disabled one, one waiting for the restart, one never disabled, a stale
flag on a refused add-on); every refusal with its exact sentence (404,
the 409 for `removed`, for a busy uninstall and for a refused add-on, and
the two 500 sentences); the JSON answer (with and without
`restart_needed`, the 15-character id, a buffer too small); the routes
(`disable`, `enable`, with a query; `disabled`, a trailing slash, `Disable`,
an empty id are no route; the old two unchanged); the security log
detail (the four words, the longest id and word within the 31 characters
the record keeps, a cut one); and `disabled_by` in an add-on's part of
`GET /api/addons` (`user`, `crashes`; none for a recovery hold, a running
or an enabled add-on) with the state names. The glue (the flag file's
I/O, the stop on the `addon_run` task, the handler, the audit calls) runs
on the device. security_log's host suite checks the new event's name and
class.

After review (`test_disable_more.c`, 7 tests; the last two from the second review: the flag keeps the total and the streak apart and reads a flag without `streak`, and `disabled_flag` in the list of a refused add-on): the crash verdict (limit 5:
restart at crashes 1 to 4, disabled at the 5th, the total still counted;
limit 3: disabled at the 3rd; limit 20; a clean run of 10 minutes starts the
count again; limit 0: the old limit stops it at the 3rd, not three spread
over more than 10 minutes), an enable while a disable is under way
(`409` with its sentence; a disable and an enable of a disabled one are
not refused), the records of the failures (`partly removed`, `disable
unsaved`, `auto unsaved`, the 31-character case), and `disabled_by`
`restart` without a streak against `crashes` with `crashes_in_a_row`.

The `.wca` package (2026-12-29, `test_wca.c`, 17 tests; four more below): a valid package (manifest,
`ui.json`, two `.be` files, an empty one) fed whole and in pieces of 1, 7, 511, 512, 513, 700
and 1024 bytes with the same callbacks each time, `./` names and the GNU magic, the end
(no end blocks, two zero blocks, the record padding to 10240 bytes, a non-zero byte in
or far after the padding refused, one zero block, a header after a zero block), the
`ADDON_WCA_MAX` arithmetic (200 KB, a whole record), a bad checksum, bad magic, not a tar,
every non-file type (folder, symlink, hard link, pax `x`/`g`, GNU `L`/`K`, others) and
a NUL type that is accepted, `a/b.be`, `../x.be`, `./sub/x.be` and a prefix (top-level
sentence), `kv.json`, `disabled`, a leading `.`, upper case, a space, `.bex`, `..`
(the not-allowed sentence with the name; 30 and 31 character names pass, a 32 character
one is cut to 31, non-ASCII shown as `?`), a manifest not first (a `.be` first, a `ui.json`
first), a duplicate (`.be` and manifest), 32 files pass and a 33rd is refused, each size
cap at the cap and one over, the package cut inside data, inside padding and inside a
header, an empty package, a missing main file, the glue's refusals (the begin and the
manifest's end; sticky; no later file begins), the firmware check (`>=6.0.0` against
`6.0.0-beta.1924`, older and newer, `10.0.0`, empty and absent, twelve wrong forms
including `6.0` and `>=6.0`) with both sentences, the route `/api/addons/install` (and the
paths that are not it), the package kinds an upgrade does not copy, the install's
sentences, the audit detail (cut to 31) and the 200 answer (escapes, and no overrun at
any buffer size).

The `publish` rules (2026-12-29, `test_publish.c`, 12 tests): the permission
name (parsed, listed after `logger`, case and `publish.value` refused, its bit
apart from the others, a manifest that grants it), `ttl_s` (1 and 86400
accepted, a whole real accepted; 0, negative, 86401, fractional, NaN and inf
refused, the sentence), the unit (7 characters, not 8), each refusal line
with its exact sentence and the 31-character cut, the name list (kept once,
forget, the 65th name drops the oldest, a 32-character name never listed),
the prune of a full list (names the table no longer has go first, the order
of the others kept, the oldest drops only when none is gone, no lookup while
there is room), the `unpublish` refusal sentence (with the 31-character cut)
and its shared rate bucket, the over-rate W line (at once for the first drop,
then once a minute with the count since the last line, `publish:` or
`unpublish:` by the call dropped), the `unpublish` refusal line limited to
one a minute with the held-back count and kept apart from the over-rate
counters,
the clear at the stop (each listed name once, none after an unpublish, the
list empty) and the call rate (burst of 20, then 10 a second).

After review (2026-12-29, `test_wca_fields.c`, 4 tests): a name field of 100 bytes with no NUL (the
not-allowed sentence, cut to 31 characters; `manifest.json` plus 87 more bytes is not the manifest), a
NUL inside the name field (`manifest.json\0/../y` is judged as `manifest.json`, `x.be\0/../y` as
`x.be`, a `/` before the NUL is the top-level sentence), the size field (an 8 or 9, a letter, a stray
byte, blanks, 11 and 12 digits over 4 GiB and GNU base-256: the not-a-.wca sentence; twelve digits
with no NUL and a small value are read as that number, as tar writers allow), and the sentences and
constants of the install route (the put-back `500`, `ADDON_WCA_MAX` of 200 KB with the data padding,
`.inst` and `.old_`). The folder lock and the recovery are glue and run on the device.

Recovery's decision (2026-12-29, `test_wca_recover.c`, 3 tests): all eight combinations of `<id>` exists,
`<id>` has a `manifest.json` and `.old_<id>` has one (discard without a good old folder; restore when
`<id>` is missing; replace when `<id>` has no manifest; discard when both are good; a manifest in a
missing folder is taken as missing), and the `updated to <version>: restart the WiCAN to start it`
sentence, also with a 15 character version. The file checks, the lock and the slot mark are glue.

Third review (2026-12-29, `test_wca_recover.c`, 1 test; 119 in all): the four new sentences
word for word (the unfinished update `409`, the `.old_<id>` that could not be removed `500`, the
uninstall's second `409`, the `load()` `io_error`) and the longest id inside the buffers that
hold them. The folder checks, the lock and `load()` itself are glue and run on the device.

The `logger` and `sd` additions (2026-12-18) have no measured footprint
yet: their statics are PSRAM (`addon_sd.c`: a 16 KB read buffer and the
list; the slots grow by the name table, about 0.6 KB each) and one
internal `.bss` pointer.

The glue (the registrations, the trampolines, the readers under the
lock, the handler in its VM) runs on the device: `docs/addon_phase3_device.md` of the Phase 3 notes, with its
round-trip add-on.

The VM side (the deadline raised from the hook, the refused block as a
memory error inside the protected call, the meter back to 0 after the
VM is deleted) was checked against this Berry built natively (the Phase 0
measurements). On the device: the hello add-on of the Phase 0 notes.

The `ble` block and the combination check (2026-12-28, `test_ble_check.c` 13 tests): the block's defaults (no block: any `ble.*` permission scans), its values and edges, every manifest refusal with its sentence (`connect` lease, long and nonsense, the three ranges, `every_s` below `lease_s` in either key order, the wrong kinds), each check row alone with its whole sentence, a clean combination, nobody needing Bluetooth, the cap at 4 and at 5 (non-scanners neither named nor counted), all rows together in order and cut short, the worst case of 8 ids of 15 characters whole, the states that count, and the `ble_check` JSON.

The shared scan (2026-12-28, `test_ble_share.c` 11 tests): the defaults filled in, the union (the highest duty, a tie to the shorter interval in either order, window and interval from one subscription, the duplicate filter only when all ask), the controller's plan (start, keep, restart on a join and on a leave, the filter going off and back on, stop with the last one), the software duplicate rule and the seen-set (type counts, a new scan starts over, the 65th address takes the oldest place), the cap and both refusal sentences whole in the W line, each filter getting only its matches, and tables that are apart. The stop barrier, the restarts and the busy count run on the device (no NimBLE here) and are the PC harness's.

Connecting (2026-12-30, `test_ble_conn.c` 14 tests and `test_ble_conn_more.c` 8; 22 of the 206): every_s timing (rounded up, the first connect free, a clock that went back, the edges 1 s and a day), the lease end, the gate of a connect in the order of its refusals with each sentence (`ble.connect needs the permission ble.connect`, `this add-on has a connection already`, `the next connect is allowed in N s (every_s)`), the disconnect reasons (the status words win, then lease_over and closed, HCI 0x08 is timeout, else peer), the failure texts, a value cut at 256, the event queue (order, wrap, a notification replacing its own characteristic's, making room by dropping the oldest notification only, FULL when none), the table of requests waiting, the subscriptions (the 9th refused), the address-type hints, every option with its sentence and range edge, the callback keys; and the permission (`ble.connect` includes `ble.state`), the manifest (lease and long, the defaults 20 and 60 with no block, `every_s` 86400 kept whole, each refusal with its sentence), the combination check (clean, off, lean, more than 2 long, the warn row, the Wi-Fi info row, 8 add-ons of 15-character ids in a 400-character row) and the list fields. The glue (queue under the spin lock, the Berry calls, the lease on addon_run) runs on the device and in the PC harness, which has a stand-in for the central (`harness.ble_peer()`, tests/device/bleconn).

The Bluetooth additions (2026-12-28, `test_ble.c` 11 tests and
`test_ble_core.c` 7): the advertising payload parser (every type: flags,
both name kinds and which wins, the 16, 32 and 128 bit lists, service data
of 16, 32 and 128 bits, manufacturer data; malformed: empty and NULL, a
length that runs past the end with what came before kept, a zero length
that ends it, a length of 1, manufacturer data under 2 bytes, service data
shorter than its UUID, a 128 bit list of 15 bytes, unknown types; oversize:
31 bytes looked at, the structure that crosses 31 dropped, 8 UUIDs and 4
service data kept, the first manufacturer data kept), the UUID text (16,
32, 128 bit, with and without dashes, either case, the long form of a short
UUID equal to it, the order on the air, each refusal), the filter (no
filter, UUIDs in a list and as service data, the company id, the name
prefix and its case, the signal at its limit and past it, every filter
set must match, a payload without the thing asked for), the permissions
(`ble.state`, `ble.scan` including `ble.state`, the order as listed, none,
`ble.x`, `ble` and `ble.scan:180F` refused with their sentences), the
`ble` object of `GET /api/addons`, the report table (oldest first, the
latest per address in its old place, full: dropped, a freed place reused,
the order across a wrap of the count), the delivery rate (one token at first and no burst, one
per period, a quiet minute refills one, no window of a second above the
rate at 20, 10, 7, 3 and 1 a second, the bounds 1 and 20, a clock that stood still or
went back), the options of `ble.scan` (every range at its edges and one past it with its sentence, the window past the interval, more than 4 UUIDs, a 16 character prefix, a wrong kind: a fraction, `dup_filter`), the check that a scan is still the owner's after Bluetooth went off, and that every refusal sentence comes whole into the W line (the line of `addon_warn` is 192 characters, it was 96) and the 100 ms of `on_state`. The binding, the callback and the
deliveries run on the device (no Berry here); the `ble` stand-in for the PC
harness is the add-on repo's.

Restart of one add-on (2026-12-29, `test_restart.c` 11 tests): the states that
may restart (running, crashed with either reason, stopped), each refusal
with its exact sentence (turned off by the user, by crashes and until the
next boot, and the engine's disable in flight; removed, also over a flag;
a replaced folder on a running, crashed and stopped add-on; invalid, loaded,
skipped and enabled, and any state with no task; stopped for sleep, said
before a replaced mark and only for a stopped one), every state of the
engine against its one answer, the route `/restart` (with a query, and
`restarts` and `restart/x` refused), the audit word `restarted` and the
answer's JSON, a stop for sleep that waits (running, crashed and stopped
refused, the earlier sentences still first, allowed again after it), the 500
sentence of an add-on that did not start again (detail, the state's word, the
longest detail, a cut buffer) and the `restartable` field of the list. The task's stop and start, the settings read again and the
HTTP handler run on the device.

The permissions API (2026-12-30, `test_perm_api.c`, 9 tests): `addon_manager_perms_parse()` with every name,
a `serial:VID:PID` read back, an empty list, each refusal with its exact sentence (unknown, wrong case,
malformed serial ids, empty and NULL names, 32 characters, a fifth serial id) and nothing left half
granted, the bounds (31 characters fits, 255 names fit and 256 do not, four serial ids and a repeat), a NULL
or short `why`, and the same sentences as the manifest parser for the same lists; `addon_manager_perms_added()`
with the new permissions in the manifest's order, nothing added both ways, a NULL old set, the ble
implications (`ble.scan` and `ble.connect` cover `ble.state`, not each other; a new `ble.state` next to
`ble.scan` is not named twice), the serial cases (`serial` covers an id, an id does not cover `serial`, a
new id named alone, `serial` alone when the new set has both), a cut or NULL or zero-size output, and
`addon_perms_same()`.

The install from a buffer (2026-12-30, `test_install_buffer.c`, 11 tests; the last, `test_install_from_check`, is from the review of the update checker): the manifest `firmware` field with
a pre-release (`>=6.0.0-beta.1929` against 6.0.0-beta.1928, 1929, 1930, 6.0.0, 6.0.1, 6.1.0-alfa.1, 5.9.9,
6.0.0-alfa.99999 and a git-describe tail; the alfa and beta orders; N as a number; `>=6.0.0` and the empty
field unchanged; an unparsable running version as 0.0.0; 17 forms refused as `FW_FORM` and the two sentences
word for word); the check of the id, version and permissions against a release list (a match, no wants,
each mismatch with its exact sentence, the id and version judged before the permissions, fewer or more
permissions either way, the ble and serial implications); and a package fed to the reader in 1 KB pieces
with the check at the manifest's end: a mismatch stops it after `manifest.json`, with no other file begun.
`addon_wca_from_check()` (`want_from`, checked under the folder lock in `place()`): no options or no `want_from` check nothing; the version the update started from, or none for a new install, passes; a manual install, an uninstall, a new install and a downgrade in between each refuse with `the add-on changed while the update was fetched (it was X, it is now Y)`, 409, `none` for no folder. `by_device` logs the install via the device (the update job) instead of via HTTP; `addon_manager_install_busy()` is the restart hold's question. Glue, device.
`addon_manager_firmware_ok()` (2 tests): a bare `min_fw` against beta builds, a release, a higher number, the strict pre-release order, a git-describe tail; NULL, empty, a `>=` form, `6.0`, `rc.1`, a NULL or unparsable running version and a `min_fw` over 47 characters.
The staging, the swap, the folder lock and the audit record are glue and run on the device.

Stability fixes (2026-12-30, 3 tests: `test_publish_note_clears_dropped_name` in `test_publish.c`, `test_disable_no_psram_reason` in `test_disable.c`, `test_sd_folder_path` in `test_logsd.c`; 226 to 229): a full list's dropped live name is passed to the clear callback, and only that one (not a name pruned because it is gone already, not when there is room, not for a name already on the list, not with a NULL callback); the reason `no_psram` (its name, the way back from the name, `addon_reason_is_crash()` false for it and true for `oom`, `exception`, `timeout`, `cpu`); the SD folder path of an uninstall (`/sd/addons/<id>`, nothing for an empty, NULL, `..`, `a/b`, `../x` or upper-case id, and nothing for a buffer that is too small, so a delete can never reach `/sd/addons` itself). The glue (the uninstall's SD removal and its `sd` answer, the nested `log()` guard, the retry without a count in `addon_crash.c`) runs on the device; the PC harness (62 of 62 tests) has a stand-in for `filesystem_delete_tree`.

Discovery (2026-12-31, 21 tests: `test_ble_disc.c` 10 and `test_usb.c` 11; 229 to 250): the words of the GATT properties (each bit alone, all eight in the order of the bits, none), the grouping of the flat entries into services with characteristics (a service with none, characteristics before any service skipped, nothing, a full buffer of 128), the size of the buffer (20 bytes an entry, 2,560), the UUID text an add-on is shown and its round trip through `addon_uuid_parse` (16, 32 and 128 bit), the table that allows one discovery at a time (a read is no discovery, the next may begin once the answer is taken, the sweep of a link that ended), the refusal sentences (`a discovery is running already`, `not connected`, `no memory for the discovery`), the event queue's rules for the new event (never replaced, room made by dropping a notification, FULL when there is none); the USB class words (every code and the others), the device's class word (its own, the first interface's when 0, `other` with none), the 4-digit lower case IDs, the BCD text (`2.00`, `1.10`, `12.34`, a short buffer), the speed words (1 to 3, 0, 4, 5, 255), the endpoint direction and type words (the bits above the type ignored), the clamp on the snapshot's arrays; and the permission `usb.info` (parsed, twice granted once, a bit of its own, in the manifest and in the order of GET /api/addons, default deny, ten near misses such as `usb`, `usb.inf`, `USB.INFO` still refused with `permission "<name>" is not known`, the permissions API, an update that adds it names it). The glue (the copy on the host task under the spin lock, the Berry lists, the module's registration) runs on the device and in the PC harness (69 of 69 tests; `harness.ble_services()`, `harness.ble_hold()` and `harness.usb_device()` are its stand-ins; tests/device/blediscover and tests/device/usbinfo).

Stream mode (2026-12-31, `test_ble_conn_stream.c`, 9 tests; 270 to 279): stream notifications of one characteristic queue in order with none replaced and no gap, a plain subscription beside it still replaces (and its delivered value reports the gap), a full queue drops the oldest notification and the next one of that characteristic only reports the gap, once (another characteristic none; non-notification events never carry it), the subscription table's stream flag (off by default, a new subscribe sets it either way, gone with the entry), a stream switched to plain with notifications waiting (the newest in the oldest's place, the others removed and counted, in order), the gap marks forgotten at the end of a link and for one unsubscribed characteristic, a full mark table giving up a mark of an unsubscribed characteristic before a live one, and the option sentences (`ble.subscribe: unknown option streem: the only one is stream`, an empty key, a case difference, a key cut at 24 characters, `ble.subscribe: stream must be true or false`). The Berry parsing runs in the PC harness (`tests/device/bleconn/test/stream.be`, 78 of 78 tests).

The `crypto` module (2026-12-31, 20 tests: `test_crypto.c` 11 and `test_crypto_ecdh.c` 9; 250 to 270), against known answers: MD5 (RFC 1321: seven strings, the empty one included), SHA-256 (FIPS 180: empty, `abc`, the 448-bit and the 896-bit messages), HMAC-SHA-256 (RFC 4231 cases 1, 2 and 6, an empty key and empty data), HKDF-SHA-256 (RFC 5869 cases 1 and 3, an empty salt as none, `len` 1 and 255 and the refusals 0 and 256), AES-128 and AES-256 in CBC (NIST SP 800-38A F.2.1, F.2.2, F.2.5, F.2.6, with and without PKCS7), ECB (F.1.1, F.1.5) and CTR (F.5.1 with its carry, F.5.5, a cut length, a nonce left unchanged), PKCS7 for 0, 3, 16, 31 bytes (against python-cryptography) and every length from 0 to 48 with a 32-byte key, the decrypt that finds bad padding (pad byte 0, 17, 255, a wrong inner byte, one byte short: each `BAD_PAD`, the plain text wiped from the output), a length that is not whole blocks or is empty (the same nil), a block of 16 bytes of 0x10 (an empty text), the sizes (no pad and 15 bytes, a key of 24 or 0 bytes, an output too small, nothing without pad); the argument rules with their exact sentences (4096 bytes, key, iv, nonce, block, the multiple of 16 without pad, `random` and `hkdf` ranges, the curve names, the private key sizes) and the four nil texts; ECDH on secp160r1 (two fixed key pairs and a pair with a private key of `n - 1`, python-ecdsa 0.19.2: the public key of each private key, the shared secret both ways, raw and `0x04` forms), secp256r1 (python-ecdsa) and x25519 (RFC 7748 6.1), the key and secret sizes, the curve names (exact, case sensitive), the peer keys refused (a byte of X or Y changed, (0, 0), X = Y = all ones, one short, two long, a `0x05` prefix, x25519 u = 0 and u = 1, 33 bytes, 31 bytes, the top bit of u ignored) with the secret left untouched, the private keys refused (0, `n`, above `n`, all ones; `n - 1` accepted; x25519 clamps anything), fresh key pairs on all three curves (the public key is the private key's, each pair new, the secret the same both ways), the EcoFlow round trip (secp160r1, `key = secret[0..15]`, `iv = md5(secret)`, AES-128-CBC) and a timing report (printed, not asserted). The glue runs on the device and in the PC harness (75 of 75 tests, 70 before and 2 of another add-on; `tests/device/cryptotest`: the vectors through Berry, the nil on bad padding and `crypto.error()`, every refusal with its sentence, the 4096-byte limit of each function, the EcoFlow round trip, the key pairs of the other curves).

The device picker (2026-12-31, 21 tests: `test_ble_pick.c` 12 and `test_ble_pick_manifest.c` 9; 279 to 300): the value of a `ble_device` setting (the empty text, an address in either case, the ` public` and ` random` suffixes in any case, and a dozen bad ones: a stray space, a wrong suffix, two spaces, no space, dashes, a bad digit, a short address), the address with its suffix and the type it reports (none, public, random; a refused one changes nothing) and the two conflict sentences, the picked-only match (a list of values, an empty value never matching, not even the all-zero address), the results table (add, the strongest RSSI kept, a name kept once seen and replaced by a new one, an address of another type as another device, names cut at 29 and shown as printable ASCII, a full table of 20: dropped when not stronger, replacing the weakest when stronger, an update still going through; strongest first, a tie in order of arrival), the filter (every device, the name prefix in either case on a complete and a short name, longer than the name, no name; UUIDs as any one of them; both given), the scan request (20 ms of 20 ms, duplicate filter off; it wins the merge against a default and a lazy request, the controller plan when it leaves, when the last one leaves and when it is alone; the cap is 4 add-ons + 1), the time rules (30 s, 10 s without a GET at the edge, rounded-up seconds left), the JSON (nothing, a table of two read back with the real JSON parser, an error escaped and left out when empty, the worst case of 20 quote-heavy names and a long error that still fits 4,096, a buffer too small giving no answer at all, the 202), a POST's request by its sequence numbers (not taken, taken, abandoned while the scan starts, replaced), the route `/find` (with a query, a longer path refused) and every sentence word for word. The manifest: the type with its filter (a text or a list of UUIDs, a long UUID, any member order, a filter before the key, unknown members skipped, an empty filter, the largest filter), the defaults (empty, an address, with a suffix, in the pool), each refusal with its sentence (`max_len`, `min`, a default that is no address or not a text, a filter that is no object, a name of 0 or 16 characters or not a text, a UUID that is none, an empty list, five of them, a member other than `name` and `uuid`, a filter on an `int`, `bool` or `string`, the new type sentences), the cap of 4 and `addon_pick_find()`, the repair of a stored value (the empty text and good values kept, five kinds of bad ones back to the manifest's default); the permission (the bit, `addon_perm_ble_connect_ok` and `addon_perm_ble_picked_only`, the name, a typo refused, the update diff in both directions, from nothing and from `ble.state`, `ble.state` not named next to it) and the manifest check (the sentence without a `ble_device` setting, with a string setting, with one; the `ble` block's `connect` words). The existing tests of the type sentences, the gate and the address parse follow the new signatures. The scan's joining, the state, the host task's offer and the route are glue and run on the device.

The host suite links mbedTLS from ESP-IDF's linux target (`REQUIRES mbedtls`); like `ota_manager`'s it names the three symbols the tf-psa-crypto library calls back into (`-u mbedtls_ms_time -u esp_mbedtls_mem_calloc -u esp_mbedtls_mem_free`). The footprint of the module (flash, internal RAM) is not measured yet.
