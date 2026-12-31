# addon_update: add-on updates from the meatpi-devices add-on list

**Summary.** The device reads an add-on release list from the repository it
already uses for firmware (`<base_url><device_type>/addons/manifest.json`,
schema 1, channels stable, beta and alfa, withdrawn releases) and says which
of its INSTALLED add-ons have a newer release, and what permissions that
release would add. It follows `fw_update` (the same list-with-an-ETag
pattern, the same schedule and the same https rule) but stands on its own:
a pack of the base build that joins the boot through ext_manager, and does
not depend on fw_update. Design: `docs/addon_update_spec.md`; Jeff's
decision of 2026-12-30 is **updates only**: no catalog of add-ons the device
does not have (no `catalog` setting, no `catalog_items`, no install of a new
id). Nothing installs by itself, ever.

**Phase 2 (2026-12-30): the check.** The list, the selection, the schedule,
the settings, `GET /api/addon_update`, `POST /api/addon_update/check` and the
`addonupd` command. The install job (download, sha256, `install_buffer`,
confirm of added permissions, abort) is the next phase: the task's switch
and `addon_update_job.c` are the seam (`adu_cmd_type_t` in
`addon_update_private.h`), and the install and abort routes are not
registered yet.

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
| `addon_update_stop()` | Parks the task (`ext_manager_stop`, the sleep sequence). |
| `addon_update_check_now(&id, why)` | A check on the task; a running check answers its id. Refusals: `busy`, `busy_firmware`, `no_network`, `no_source`, `not_https`. |
| `addon_update_status(*out)` | The snapshot (`addon_update_status_t`, 7.6 KB: keep it off task stacks). RAM only. |
| `addon_update_set_source_provider(fn)` | The firmware updater's address, certificate set and channel (main's glue; `fw_update_get_source()`). |
| `addon_update_set_uplink_provider(fn)` | The uplink word and whether it costs mobile data (shown; the install job refuses a download over mobile data). |
| `addon_update_set_busy_provider(fn)` | A firmware job or an OTA upload is running: a check refuses `busy_firmware`, a scheduled one waits. |
| `addon_update_set_event_cb(cb)` | A snapshot after every check (one consumer: the HA glue, a later phase). |
| `addon_update_register_cli()` | The `addonupd` command (`status`, `check`), registered by `on_apply` behind `cli`. |

Without the providers it runs and reports: no source means `list.state`
`never` and every row `no_manifest`, no check is made, nothing crashes.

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
| `addon_update_check.c` | the check runner on the task: the source, the fetch, the parse into the view, the schedule after it |
| `addon_update_fetch.c` | the list with its ETag into a PSRAM buffer of at most 48 KB through `http_client_manager_stream`: https only, a 5xx asked once more, a refused certificate named (the pattern of `fw_update_fetch.c`) |
| `addon_update_core.c/.h`, `addon_update_list.c` | PURE, host-tested: the version grammar and order, channel visibility, the source rule, the list's address, how a check ended (404 = `no_list`, ok), the permission-name sets, the HA summary text; the bounded parse and the selection |
| `addon_update_status.c` | the snapshot: every installed add-on (from `addon_manager_list()`) against the list |
| `addon_update_settings.c`, `addon_update_http.c`, `addon_update_cli.c` | the standard's set |

## Dependencies

`REQUIRES` addon_manager (the installed add-ons, the permission API, the
firmware rule; its header is public here). `PRIV_REQUIRES`: esp_timer,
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
| the snapshot in the HTTP handler, the console and the event | PSRAM static, one each | 7.6 KB (`addon_update_status_t`) |
| addon_manager's copy of the installed add-ons | PSRAM static | 8 x 260 B |
| the list body during a check | PSRAM heap, transient | <= 48 KB (the parse's JSON tree comes on top, transient) |
| the command queue storage | PSRAM static | 4 x 8 B |
| internal `.bss` | internal | the mutex, the queue and TCB control blocks, a few flags |

Steady state writes nothing to flash.

## Tests

`host_test/` (33 Unity tests, under AddressSanitizer and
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
newest release). addon_manager's own suite has the matching 2 tests of
`addon_manager_firmware_ok()` (225 there).
