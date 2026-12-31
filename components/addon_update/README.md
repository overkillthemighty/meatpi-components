# addon_update: add-on updates from the meatpi-devices add-on list

**Summary.** The device reads an add-on release list from the repository it
already uses for firmware (`<base_url><device_type>/addons/manifest.json`,
schema 1, channels stable, beta and alfa, withdrawn releases) and says which
of its INSTALLED add-ons have a newer release, and what permissions that
release would add. It follows `fw_update` (the same list-with-an-ETag
pattern, the same schedule and the same https rule) but stands on its own:
a pack of the base build that joins the boot through ext_manager, and does
not depend on fw_update. Design: `docs/addon_update_spec.md`; the
decision of 2026-12-30 is **updates only**: no catalog of add-ons the device
does not have (no `catalog` setting, no `catalog_items`, no install of a new
id). Nothing installs by itself, ever.

**Phase 2 (2026-12-30): the check.** The list, the selection, the schedule,
the settings, `GET /api/addon_update`, `POST /api/addon_update/check` and the
`addonupd` command.

**Phase 3 (2026-12-30): the install job.** `POST /api/addon_update/install`
and `/abort`, the job on the task (the list read again, the package
downloaded into PSRAM over WiFi, size and sha256 held against the list,
addon_manager's install from a buffer, which also holds the package to the
release the list describes), the confirm of added permissions, `restart`,
`allow_downgrade`, the last result per add-on, and `addonupd install` and
`abort`. Section "The install" below.

## What the list says (schema 1)

Per add-on: `id`, `name`, `summary`, `homepage`, `releases`. Per release:
`version`, `channel`, `date`, `summary`, `notes`, `min_fw`, `permissions`,
`resources` (`psram_kb`, `sd_kb`, `cpu`), `package` (`url`, `size`,
`sha256`; `sig` is reserved), `yanked`, `yank_reason`. The parse is bounded
and pure (`addon_update_list.c`, host-tested):

- `schema` 1 and `kind` `addons` are required, `device_type` must be this
  device's (`list_wrong_device`); unknown keys are ignored.
- a release is dropped, and counted in `dropped`, when its `version` or
  `min_fw` is outside the strict grammar `X.Y.Z[-alfa.N|-beta.N]` (the
  version at most 15 characters, as an add-on manifest holds), its `channel`
  is not stable, beta or alfa, its package address is not https, its `size`
  is not a whole number in 1..`addon_manager_package_max()` (204800), its
  `sha256` is not 64 lowercase hex digits, `yanked` is not a boolean, or its
  `permissions` hold more than 12 names or one `addon_manager_perms_parse()`
  does not know (it fails closed: that release is never offered, and the
  add-on reads `needs_firmware` when it was the only newer one);
- an add-on with a bad id (1 to 15 of a-z 0-9 _) or one already seen (the
  first wins) is skipped (`skipped_addons`);
- bounds: 32 add-ons, 8 releases each, **64 releases kept in all** (the
  first in the document's order win, the rest counted in `dropped`), the
  body at most 48 KB (`too_large`). Each add-on's releases end up newest
  first;
- `min_fw` absent, null or empty: the release names no firmware and needs
  none. The parts for people (date, notes, summary, resources) never drop a
  release: a bad value is left out.

## The selection (`adu_select`)

Only a release that is visible on the channel (visible(stable) = {stable},
visible(beta) = {stable, beta}, visible(alfa) = all) and not yanked is a
candidate. The newest candidate that is newer than the installed version
and whose `min_fw` the running firmware meets is OFFERED. The firmware rule
is `addon_manager_firmware_ok()`, the one an install applies to a package's
`firmware` field: a bare `X.Y.Z` accepts any build of X.Y.Z, its betas too;
a named pre-release uses the strict order.

| Situation | `available` | `reason` |
|---|---|---|
| a newer visible release | true | `""` |
| nothing newer | false | `up_to_date` |
| the installed version does not parse | true (the newest) | `unknown_version` |
| only newer releases the firmware is too old for | false | `needs_firmware` (+`needs_fw`) |
| the add-on is not in the list | false | `not_listed` |

A channel never offers a downgrade. The row also says whether the installed
version is in the list (`known`) and whether it was withdrawn
(`installed_yanked`, `yank_reason`). A package installed this boot that
waits for its restart (`installed_version_pending`) is the version compared,
or the same update would be offered again. `added_permissions` are the
names `addon_manager_perms_added(installed, release)` finds.

Without a list the rows say why: `no_list` (the repository has none: a 404
is NOT an error, `last_check.ok` stays true), `no_manifest` (not read yet,
or the check failed), `not_https`.

## API (`include/addon_update.h`)

| Call | Behavior |
|---|---|
| `addon_update_init()` | Log and settings descriptors, the two routes. No network. Runs in `ext_manager_init_late` (order 1010, after addon_manager's 1000). |
| `addon_update_start()` | The task; the first check 150 s after the network is up (fw_update asks at 90 s), then every `check_interval_h` +-10 % (30 minutes after a failed one; 5 minutes after one that found a firmware job or upload running). Refuses (`ESP_ERR_INVALID_STATE`) when the settings did not apply. Runs in `ext_manager_start_late`. |
| `addon_update_stop()` | Parks the task (`ext_manager_stop`, the sleep sequence): an install job still before `installing` ends `aborted`; one already installing is waited for (20 s at the most), never cut off. |
| `addon_update_check_now(&id, why)` | A check on the task; a running check or one waiting in the queue answers its id (an install job running is `busy`, 2026-12-30; a full queue is `busy` too). Refusals: `busy`, `busy_firmware`, `no_network`, `no_source`, `not_https`. |
| `addon_update_install(id, version, confirm_csv, flags, &out, why)` | Ask for an update of an INSTALLED add-on (2026-12-30). The synchronous refusals, in order, then the job is queued. `ESP_OK`: queued, the same job already running (its id), or `out.already`. `ESP_ERR_NOT_ALLOWED`: refused, `why` is the code. `flags`: `ADDON_UPDATE_FLAG_RESTART`, `ADDON_UPDATE_FLAG_DOWNGRADE`. |
| `addon_update_installing()` | An install job is writing the package (state `installing`); main's restart hold waits for it (2026-12-30). Any task. |
| `addon_update_abort(&job_id, why)` | Stops the install job before `installing`: `ESP_OK` (it ends `aborted`), `ESP_ERR_NOT_FOUND` `no_job`, `ESP_ERR_INVALID_STATE` `too_late`. |
| `addon_update_status(*out)` | The snapshot (`addon_update_status_t`, 10112 B by `sizeof` on the host: keep it off task stacks). RAM only. |
| `addon_update_set_source_provider(fn)` | The firmware updater's address, certificate set and channel (main's glue; `fw_update_get_source()`). |
| `addon_update_set_uplink_provider(fn)` | The uplink word and whether it costs mobile data (shown; the install job refuses a download over mobile data). |
| `addon_update_set_busy_provider(fn)` | A firmware job or an OTA upload is running: a check refuses `busy_firmware`, a scheduled one waits. |
| `addon_update_set_event_cb(cb)` | A snapshot after every check (one consumer: the HA glue, a later phase). |
| `addon_update_ha_summary(&available, &count, names, cap)` | What the HA push says (2026-12-30, phase 5; main wires it with `ha_webhooks_set_addon_provider`): installed add-ons with an installable update, their number, and `meshtastic 0.1.5, ridgid 0.1.1` (`adu_ha_names`, cut with `, +N`). `enabled:false` answers `false`, 0, `""`. RAM only (the status builder), one caller (the poster task). |
| `addon_update_register_cli()` | The `addonupd` command (`status`, `check`, `install`, `abort`), registered by `on_apply` behind `cli`. |

Without the providers it runs and reports: no source means `list.state`
`never` and every row `no_manifest`, no check is made, nothing crashes.

## The install (2026-12-30)

Only an INSTALLED add-on can be updated (2026-12-30: no catalog). An id
that is not installed is `unknown_addon` (404), the same code an installed
add-on the list does not carry gets. `POST /api/addon_update/install`
(`addon_update/HTTP_API.md`) and `addonupd install` are the same request.

**The refusals before a job exists**, in this order (the first that applies):
`busy` (another job runs; the same id and version while its job runs answers
THAT job, 202) / `unknown_addon` / `already` (200: the named version is the
one installed or waiting for its restart) / `busy_firmware` (a firmware job or
an OTA upload) / `no_network` / `cellular_blocked` (downloads wait for WiFi,
there is no override) / `no_source`, `not_https` / `no_list`, `no_manifest`
(there is no list in memory to judge by: ask for a check first) / then the
list decides (`adu_install_resolve`): `unknown_version` and `not_visible` and
`yanked` (404), `downgrade` and `needs_firmware` (+ `needs_fw`) and
`up_to_date` (409) / `needs_confirm_permissions` (+ `added`) / `no_memory`
(the largest free PSRAM block is under size + 256 KB) / `insufficient_ram`
(internal RAM free under 24 KB or its largest block under 8 KB: the TLS
handshake). The spec's `full` does not occur: an update never adds an add-on.

**The permission confirm.** `added` is what
`addon_manager_perms_added(installed, release)` finds (ble.scan includes
ble.state, a plain `serial` covers `serial:V:P`). Nothing added: no confirm
needed. Else `confirm_permissions` must name exactly `added` as a set, in any
order, or the answer is 409 `needs_confirm_permissions` with the current
`added`. More psram, sd or cpu is shown, never confirmed. The job judges it
again on the list it just read: a release that asks for more than was
confirmed fails `needs_confirm_permissions`.

**The job** runs on the component's task and is shown in the snapshot's `job`:

| State | What happens | Ends with |
|---|---|---|
| `checking` | the path again (network, WiFi, no firmware job), the list read again (the ETag), the release resolved again for the version the request pinned (a withdrawal, a firmware too old or a changed channel is caught), the confirm again, memory | `failed` + code |
| `downloading` | a PSRAM buffer of exactly `size`; Content-Length must equal it (`size_mismatch` + detail); more than `size` bytes stop the stream; the SHA-256 is computed as it arrives; three attempts, 3 s apart, for a transport failure or a 5xx; a refused certificate, a 4xx or a wrong length is final; `received`, `total`, `pct`, `attempt` | `failed`, `aborted` |
| `verifying` | the received size, then the digest, against the list | `size_mismatch`, `sha256_mismatch` |
| `installing` | `addon_manager_install_buffer` with the id, the version and the permissions the list gave (`who` `addon_update`, `by_device`: addon_manager writes the security-log record via the device; `want_from` = the version the request saw: another version in the folder is `changed`, 409, nothing overwritten) | `install_refused` + `detail` (its sentence), `package_mismatch` (the package is not the release the list describes) |
| `installed` | `restart_needed: true`: the new files start after a restart | |

The job runs on the component's 12 KB PSRAM stack: addon_manager's install
writes every file through `filesystem_*` (the `flash_jobs` worker), so the
flash is never touched from that stack. The stack headroom of an install is
not measured yet (`stackaudit` on the unit). The buffer is freed on every path. `POST /api/addon_update/abort` ends the job
as `aborted` until `installing`; once the package is being written the answer
is 409 `too_late`. The sleep stop is an abort in the same way and never cuts
off a package being written (it waits for it, 20 s at the most). The job holds
the device awake (`sleep_manager_hold`) while it runs.

`restart:true` starts a short-lived restart task with an internal stack (3 KB,
as fw_update's) that waits 1.5 s and calls `restart_tracker_restart()` after
`installed`, so the shutdown handlers do not run on the PSRAM stack; with the
planned reason `addon_update` (value 15, appended to restart_tracker's
enum). Without it the user restarts. A downgrade only with a NAMED older
version and `allow_downgrade:true` (else 409 `downgrade`); a withdrawn release
is never a rollback target.

**The last result** of each add-on (id, from, to, state, error, detail, time)
is kept in RAM for this boot and shown as `installed[].last_result` and in
the `job` while it is the latest.

**After review (2026-12-30).** What the independent review of the install job
found, and what was done:

- A restart never cuts an install: main's restart hold (`main_glue_addon_install_hold()`)
  names `an add-on is being installed` while `addon_manager_install_busy()` (a
  `.wca` upload or the job's own install) or `addon_update_installing()` is
  true, so every restart, the firmware update's reboot included, waits for it
  (the hold's 90 s at the most). The job also looks at the busy provider again
  under the lock just before `installing`; a firmware job that began meanwhile
  ends it `busy_firmware`. fw_update itself is not changed: its reboot already
  respects the hold.
- The sleep stop sets its flags under the lock, the job looks at them under
  the same lock before `installing`: either the job has gone on (the stop
  waits for it) or it ends `aborted`.
- A command taken from the queue while the service is stopping ends its
  install job `aborted` (`adu_drop_cmd`), it does not leave the job active.
- A check request while an install job runs, in any of its steps, is 409 `busy`.
- A restart that is decided before the job starts writing stops it (2026-12-30):
  restart_tracker_restart() sets `restart_tracker_restarting()` first (before
  its hold and hooks), the job reads it under the lock next to the stop/abort
  look and ends `aborted` with `the WiCAN is restarting: try again after it is
  back`. Once `installing` the restart waits (the hold above).
- If the restart task cannot be created, the restart is not run on the job's
  PSRAM stack: the job stays `installed` with `restart_needed` (the UI says
  restart the WiCAN to finish) and a W line says so (2026-12-30).
- Quick checks: a check request while a check waits in the queue answers that
  check's id, no new queue entry (`check_queued`); a full queue answers 409
  `busy` for a check and for an install (it was 500). 2026-12-30.
- Codes: an add-on uninstalled after the request is `unknown_addon` (not
  `up_to_date`); an abort during the 3 s pause between download attempts is
  `aborted`; a download with no Content-Length says that the server did not
  send the size; an add-on that is another version in the folder than the
  update started from is `changed`. addon_manager checks that under the folder
  lock, right before the swap.
- A refused list (`list_invalid`, `list_wrong_device`, `too_large`) leaves the
  last good list and its ETag in place: it is parsed into a scratch list of the
  task's own (a second 43 KB PSRAM object) and copied over only when accepted
  (`adu_list_replace`). When the held list came from another address than the
  one asked now, it is dropped.

## Settings (`addons_update`, version 1, reboot-to-apply)

The section is `addons_update`, not `addon_update`: addon_manager owns
`addon_<word>` for an add-on whose id is `<word>`.

| Key | Default | Meaning |
|---|---|---|
| `enabled` | `true` | the scheduled check; off = a manual check still works |
| `channel` | `""` | `""` = the firmware updater's channel; else `stable`, `beta` or `alfa` |
| `check_interval_h` | `24` | 1..168 |
| `base_url` | `""` | `""` = the firmware updater's address; else `http(s)://host/...` ending with `/`, up to 128 characters. A plain `http://` value is kept as stored and never used (`not_https`), as fw_update's |
| `cert_set` | `""` | a cert_manager set; used with an own `base_url` only (the firmware updater's own set goes with its address) |
| `cli` | `true` | the `addonupd` command |

## Files

| File | Role |
|---|---|
| `addon_update.c` | lifecycle, the task (12 KB PSRAM stack: the TLS handshake and the parse run on it), the command queue, the one state object (PSRAM, under the lock), the schedule with jitter, the sleep hold, the providers, the ext_manager pack |
| `addon_update_check.c` | the check runner on the task: the source, the fetch, the parse into the view, the schedule after it; `adu_refresh_list()` is that work without a job (the install job reads the list again with it) |
| `addon_update_api.c` | `addon_update_install()` and `addon_update_abort()`: the synchronous refusals in order, then the job is created and queued |
| `addon_update_job.c` | the install job on the task: checking, downloading, verifying, installing, the end states, the restart (a task of its own), the last result per add-on, the command dropped by a stop |
| `addon_update_download.c` | the package GET into a PSRAM buffer of exactly the listed size with an incremental SHA-256 (PSA), three attempts, the abort between chunks |
| `addon_update_fetch.c` | the list with its ETag into a PSRAM buffer of at most 48 KB through `http_client_manager_stream`: https only, a 5xx asked once more, a refused certificate named (the pattern of `fw_update_fetch.c`) |
| `addon_update_core.c/.h`, `addon_update_list.c`, `addon_update_install_core.c` | PURE, host-tested: the version grammar and order, channel visibility, the source rule, the list's address, how a check ended (404 = `no_list`, ok), the permission-name sets, the HA summary text; the bounded parse and the selection; and for the install what a request is about (`adu_install_resolve`), the permission confirm (`adu_confirm_check`), the memory rules, the digest check, which failures are asked again, how addon_manager's refusal is named, the sentences and statuses of the codes and of the 400s; the job's decisions (a check request beside an install, a command taken while stopping, the code after resolving again, what a download attempt leads to, the Content-Length detail, the list swap) |
| `addon_update_status.c` | the snapshot: every installed add-on (from `addon_manager_list()`) against the list |
| `addon_update_ha.c` | `addon_update_ha_summary()`: the three HA keys' values, from the snapshot (RAM only) |
| `addon_update_settings.c`, `addon_update_http.c`, `addon_update_cli.c` | the standard's set |

## Dependencies

`REQUIRES` addon_manager (the installed add-ons, the permission API, the
firmware rule, the install from a buffer; its header is public here).
`PRIV_REQUIRES`: mbedtls (PSA SHA-256), restart_tracker (the restart after an
update asked to restart), esp_timer,
esp_http_server, console, esp_hw_support (esp_random), heap, log_manager,
settings_manager, cmdline_manager, http_server_manager,
http_client_manager, dev_status_manager, sleep_manager, ext_manager;
`espressif/cjson` through `idf_component.yml`. No dependency on fw_update.
main wires three providers (`main_glue_addon.c`, `main_glue_wire_addon_update()`).

## Memory footprint (estimated until the bench measures it)

| Item | Where | Size |
|---|---|---|
| the task stack | PSRAM static | 12288 B (headroom to be audited, `stackaudit`). The spec said 10 KB; the client's handshake wants 8 KB or more and the parse sits on top |
| the list view (`adu_list_t`: 32 add-ons, 64 releases) | PSRAM static | 43.5 KB (a release 540 B) |
| the scratch list a new list is parsed into (2026-12-30, `take_list`) | PSRAM static | 43.5 KB, the task's alone (a refused list leaves the held one) |
| the snapshot in the HTTP handler, the console and the event | PSRAM static, one each | 10112 B (`addon_update_status_t`, `sizeof` on the host: the last results are in it) |
| the last result of each add-on | PSRAM static (in the state) | 8 x 288 B |
| the package staging buffer | PSRAM heap, during a job | exactly the listed size, at most 200 KB; refused unless the largest free block is size + 256 KB |
| the job's context, the download's digest result, addon_manager's list copy | PSRAM static | about 1 KB, 0.4 KB, 8 x 400 B (the task's alone) |
| addon_manager's copy of the installed add-ons | PSRAM static | 8 x 260 B |
| the list body during a check | PSRAM heap, transient | <= 48 KB (the parse's JSON tree comes on top, transient) |
| the command queue storage | PSRAM static | 4 x 8 B |
| internal `.bss` | internal | the mutex, the queue and TCB control blocks, a few flags |

Steady state writes nothing to flash.

## Web page and Home Assistant (2026-12-30, phases 4 and 5)

The web page (`web_ui_v2`: `addons.js` and the on-demand chunk `addons_update.js`)
reads `GET /api/addon_update` (a 404 means a firmware without this component:
the page shows nothing of it). The Add-ons page has a header line ("Add-on
updates: checked 2 h ago, 1 update available - Check now"; "The release list
has no add-ons" for `no_list`; a plain sentence for a failed check), and on a
row with an update an "Update to X.Y.Z" button, Release notes (the browser
fetches `notes_url` itself), the reasons nothing is offered (`needs_firmware`,
a withdrawn installed version, a version the list does not know), the progress
of the job with Cancel, and after `installed` a banner with "Restart now /
Later". An update that adds permissions opens a dialog with one plain sentence
for each, and "Install and allow" sends them back as `confirm_permissions`; a
409 `needs_confirm_permissions` opens it again with the device's new list. The
Updates card (System > Firmware update) has one row, "Add-ons: N updates
available - Open Add-ons" or "up to date", no buttons. The settings of
`addons_update` have labels, help and the name "Add-on updates" in `index.html`.

The HA push carries `addon_update_available` (always, like
`fw_update_available`), `addon_updates` and `addon_updates_list` (at most 96
characters) from `addon_update_ha_summary()`; only installed add-ons count.

## Tests

`host_test/` (52 Unity tests, under AddressSanitizer and
UndefinedBehaviorSanitizer; its README): the version grammar and order, the
channels, the https and base-URL rules, the list's address and the notes
address, the source rule (the firmware updater's or an own one, the channel
from either), how a check ends (a 404 is `no_list` and ok, every error
code), the permission-name sets, the HA summary text and its cut; the list's
parse (the worked example read back, unknown keys, every refusal of the
document with its sentence, every malformed release dropped on its own, the
permission rules, the id rules, text fields, the order, the 48 KB, 32
add-ons, 8 releases and 64 in all bounds, a refusal leaving nothing); the
selection (the table of rows above, newest visible, withdrawn skipped,
channels, `min_fw` with the real addon_manager rule, the installed
version's flags, no downgrade, an unreadable installed version, a blocked
newest release). The install's pure half (10 tests, `test_install.c`): the
resolve (the offered release, `up_to_date`, `needs_firmware` with `needs_fw`
for the offer and for a named release and a rollback target, a named newer
release, `unknown_version`, `not_visible`, `yanked`, `downgrade` with and
without `allow_downgrade`, a pre-release older than its release, an installed
version that does not parse, `already`, `unknown_addon` for an id that is not
installed or not listed, with every code's HTTP status); the confirm (nothing
added, fewer permissions, the set in any order, a name twice, a stale confirm,
a confirm for what is not added, the implications); the memory bounds to the
byte (size + 256 KB, 24 KB and 8 KB, Content-Length one more, one less,
unknown); the digest (a known SHA-256, `size_mismatch` before
`sha256_mismatch`, upper case refused); which failures are asked again;
addon_manager's real refusal sentences named `package_mismatch`; every
sentence of every code and the 400s that name their field; the id, version and
permission-name rules of the body. The job's decisions (9 tests, `test_job.c`,
from the review; 2026-12-30: a check joins one waiting in the queue, and the
order of the start decision: stop, restart decided, firmware job): a check request with no job, a check running and an install
in each state (joined only for a check); a command taken while stopping (an
install of its own job ends it, a check, an older or newer job, no job and a
check job end nothing); the code after resolving again (an uninstalled add-on
`unknown_addon` whatever the plan says, the plan's code, `up_to_date`); the
download after an attempt (a retry until the last attempt, a stop before the
pause is an abort, on the last attempt and for a final code the failure
stands); the Content-Length detail (-1 and any negative say the server did
not send the size, a number, 0, a size over 4 GB, a short buffer); the list
swap (nothing held and refused, taken, each refusal keeps the good one, the
next good one replaces it whole); `changed` named from addon_manager's real
sentence, its text and status. The device-only parts (the task, the
download, the PSA digest, the route) are covered by the build and by the
device checks u2 to u9 and u11 of the spec. restart_tracker's suite checks
the new planned reason (value 15, `addon_update`, `invalid` moved to 16).
addon_manager's own suite has the matching 2 tests of
`addon_manager_firmware_ok()` (226 there, with the `want_from` check).
