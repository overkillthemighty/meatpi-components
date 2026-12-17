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
`ext_manager_init_late()` (after `event_manager_init`), its start in
`ext_manager_start_late()` (before `event_manager_start`), its stop in
`ext_manager_stop()` (sleep). main calls nothing of it. Without a
`/data/addons` folder it creates no task.

This is Phase 2 of the design (Discussion #1135): the engine core and the
bindings an add-on needs to run on its own. Rule actions, status rows,
values, settings, the serial port and installing a `.wca` package come in
later phases.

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
| `firmware` | | kept; checked when packages are installed (a later phase) |
| `permissions` | `[]` | a list of names; kept (a later phase checks them) |
| `resources.psram_kb` | 64 | 16 to 1024: the VM's cap |
| `resources.internal_kb` | 0 | must be 0 |
| `resources.cpu` | `low` | `low`: 50 ms a callback, 5 % of every 10 s; `normal`: 200 ms, 20 % |

Other keys are skipped, so a newer manifest loads. A refused manifest
leaves the add-on `invalid` with one sentence saying why (GET
`/api/addons`, and a W line).

### The bindings

| Binding | What |
|---|---|
| `log(...)`, `print(...)` | one I line, `<id>: <the values>` |
| `millis()` | ms since boot |
| `every(ms, fn)` → id | `fn()` every `ms` (100 ms to a day) |
| `after(ms, fn)` → id | `fn()` once, `ms` from now (0 to a day) |
| `cancel(id)` → bool | stops a timer of the add-on's own |
| `emit(name [, {key: value}])` → bool | publishes an event whose source is the add-on's id, whatever it asks for; `name` 1 to 15 of `a-z 0-9 _ .`; up to 6 values (numbers, bools, texts of 47 characters); 10 events a second, bursts of 20 (past that the event is dropped and counted, never queued, so the firmware's own events keep their place); false while the event manager does not run (the main file runs before it starts) |

Each add-on has 16 timers at most (128 in all: 8 add-ons never run
short). Event keys are kept for good (event_manager keeps the pointer);
each add-on brings 16 new keys at most.

Berry's own modules are there (`string`, `math`, `json`, `gc`, ...)
except four, which `import` answers with nil: `introspect` (with
`bytes()` it reads and writes any address), `global` (the engine's own
globals), `debug` and `solidify` (they write through the console port
script_engine captures). Files are not there either (`be_fopen` opens
nothing). An add-on's `deinit()` methods do not run when the engine
deletes its VM: there they would run outside the protected call and
without a deadline.

An add-on's events can be seen in `GET /api/events/log`. A rule matches
declared events only, and Phase 3 declares an add-on's events from its
manifest.

### Limits and what happens past them

| Limit | How | Then |
|---|---|---|
| PSRAM | every block of the VM is charged to the add-on (Berry's heap hook, `berry_port.h`); past `psram_kb` the block is refused, Berry collects garbage and tries once more, then raises a memory error inside the protected call | stopped, `oom` |
| a callback's time | Berry's observability hook every 4096 instructions (under 1 ms); past the deadline it ends the call with `be_exit()`, which Berry's `except` cannot catch (a raised `timeout_error` can be: a loop that catches every error kept going) | stopped, `timeout` |
| the main file's time | 2 s | stopped, `timeout` |
| CPU share | the callbacks' time in a 10 s window, judged at each callback | stopped, `cpu` |
| an error the add-on did not catch | | stopped, `exception`, with Berry's message |
| memory left behind | the meter after the VM is deleted | a W line; the meter starts at 0 again |
| PSRAM free at its start | its cap plus 256 KB must be free | stopped, `oom` |

Each start is an I line: `<id> <version> running (<n> of <cap> KB of
PSRAM, <size> bytes compiled in <ms> ms)`.

A stopped add-on's VM is deleted and its timers go; the event
`addon.stopped {id, reason}` is published (a declared source: a rule can
act on it). It starts again 10 s later. Its third crash within 10 minutes
leaves it `disabled` until the next boot. At sleep every add-on is
stopped (`stopped`, `sleep`).

**Internal RAM, zero by construction.** The VMs' heap is PSRAM
(`heap_caps_malloc(MALLOC_CAP_SPIRAM)` in `berry_esp_port.c`), the
engine's buffers are PSRAM `.bss` or `heap_caps_malloc(...SPIRAM)`, and
nothing on the add-on path calls plain `malloc`, `strdup` or cJSON (a
plain malloc of 32 bytes or less lands in internal RAM,
`CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL`): the manifest is read by a scanner
of its own (`addon_manifest.c`) that allocates nothing.

## API

| Function | What |
|---|---|
| `addon_manager_init()` | log descriptor, the `addon.stopped` source, `GET /api/addons`; from `ext_manager_init_late()` |
| `addon_manager_start()` | reads `/data/addons`, creates the task, which starts the add-ons; from `ext_manager_start_late()` |
| `addon_manager_stop()` | every add-on stopped (sleep); the task looks at its inbox between callbacks and between starts, so it waits 3 s at most (a main file runs 2 s at most); from `ext_manager_stop()` |
| `addon_manager_list(out, max)` | a copy of the add-ons' state (`addon_info_t`); any task |
| `ADDON_MAX` | 8 add-ons |

`GET /api/addons`: see the firmware's `components/HTTP_API.md` §6e12b.

## Dependencies

`PRIV_REQUIRES berry event_manager ext_manager filesystem
http_server_manager log_manager esp_timer esp_http_server`. Its phases
come from ext_manager, so it needs event_manager's and the HTTP server's
init before it, and the filesystem started; main provides that order.

Upstream hooks it uses, new with it: `berry_port_set_heap_hook()` (the
berry component), `event_manager_source_declared()`, ext_manager's
`WICAN_EXTENSION` and its two late phases. `BE_VM_OBSERVABILITY_SAMPLING`
is 13 (it was 20; script_engine sets no hook and runs as before).

## Settings

None. An add-on runs when its folder is there.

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

The engine never touches the flash from its PSRAM stack: every file goes
through `filesystem_*`, which hands the work to the `flash_jobs` worker.

## Tests

`host_test/` (17 tests): the manifest (every key, the defaults, unknown
keys skipped at any depth, escapes, each refusal with its sentence,
malformed JSON, the 4 KB and depth limits), the names (ids, file names,
event names, states, reasons), the PSRAM meter (the VM's creation never
refused, the cap, the peak, never below 0), the CPU window (the two
classes, a burst judged before the window ends, the reported duty), the
crash limit (three in 10 minutes, spread out), the event-key pool (shared
keys, each add-on's 16), the emit rate and the timer wheel (order and ties, the periodic beat with no catch-up burst,
cancel by its owner only, the per-add-on and total limits, ids past a
wrap).

The VM side (the deadline raised from the hook, the refused block as a
memory error inside the protected call, the meter back to 0 after the
VM is deleted) was checked against this Berry built natively (the Phase 0
measurements). On the device: the hello add-on of the Phase 0 notes.
