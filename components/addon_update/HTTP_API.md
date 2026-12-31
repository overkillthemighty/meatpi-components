# addon_update: HTTP API reference

> Implemented 2026-12-30 (`addon_update_http.c`, own routes; phase 2: the
> snapshot and the check; phase 3: the install and abort routes).
> Conventions: `components/HTTP_API.md` section 1. The same
> sign-in as the other write routes. Errors carry the house `error` text
> plus a snake_case `code`: `{"error":"<human>","code":"<snake>"}`.

## GET /api/addon_update

The snapshot. Never mutates, never fetches.

```json
{"enabled":true,"channel":"alfa","channel_from":"firmware",
 "list":{"url":"https://raw.githubusercontent.com/meatpiHQ/meatpi-devices/main/wican_pro/addons/manifest.json",
         "state":"ok","dropped":0,"addons":4},
 "cellular":{"policy":"wifi_only","uplink":"wifi","is_cellular":false},
 "busy_firmware":false,
 "last_check":{"time":1767132000,"ok":true,"error":"","etag_hit":false,"age_s":60,"next_in_s":86340,"count":2},
 "updates_available":1,
 "installed":[
  {"id":"meshtastic","name":"Meshtastic","state":"running","installed":"0.1.4","pending":"",
   "known":true,"installed_yanked":false,"yank_reason":"",
   "latest":{"version":"0.1.5","date":"2026-12-30","summary":"A command in both lists asks for a code.",
             "size":71680,"notes_url":"https://raw.githubusercontent.com/meatpiHQ/meatpi-devices/main/wican_pro/addons/notes/meshtastic/0.1.5.md",
             "min_fw":"6.0.0-beta.1928","permissions":["serial","publish","store","values.read"],
             "resources":{"psram_kb":192,"sd_kb":1024,"cpu":"normal"}},
   "available":true,"installable":true,"reason":"","needs_fw":"",
   "added_permissions":["values.read"],
   "last_result":{"from":"0.1.3","to":"0.1.4","state":"installed","error":"","detail":"","time":1767100000}}],
 "job":{"id":3,"active":false,"addon":"meshtastic","version":"0.1.4","from":"0.1.3",
        "state":"installed","received":65536,"total":65536,"pct":100,"attempt":1,
        "error":"","detail":"","restart":false,"restart_needed":true}}
```

- `channel` and `channel_from`: the channel the list is read for and where
  it comes from, `own` (the setting `channel`), `firmware` (the firmware
  updater's) or `default` (stable: nothing said anywhere).
- `list.state`: `never` (not read yet, or no address to read), `ok`,
  `no_list` (the repository carries no add-on list at that address: HTTP
  404, a calm note and NOT an error), `error` (the last check failed; the
  last good list, if any, still stands), `not_https` (the address is plain
  http: it is kept as stored and nothing is asked over it). `list.url` is
  the address of the list, `""` without one; `list.dropped` the releases
  the parse left out (malformed, or over a bound); `list.addons` the add-ons
  in the list.
- `busy_firmware` (2026-12-30): a firmware job or an OTA upload runs. A check
  refuses `busy_firmware` meanwhile and the scheduled one waits.
- `last_check` is `null` before the first check (then `next_in_s` sits at the
  top level, `-1` for no scheduled check). `error` is a code: `fetch_failed`,
  `http_<status>` (a 5xx answer is asked once more after 5 s), `truncated`,
  `too_large`, `list_invalid`, `list_wrong_device`, `etag_without_list`,
  `not_https`, `no_memory`, `bad_url`, and for a refused certificate
  `cert_expired`, `cert_future`, `cert_name`, `cert_untrusted`, `cert`. A
  404 is `no_list` with `ok:true`.
- `installed`: every installed add-on, in addon_manager's order (an
  uninstalled one waiting for its restart is left out). `state` is
  addon_manager's (`running`, `disabled`, ...); `installed` is the running
  version, `pending` the version of a package installed this boot that
  starts after a restart (`""` none). `name` is the list's name, else the
  id. `known`: the installed version is one the list names (`false` for a
  build of one's own); `installed_yanked` and `yank_reason`: the release the
  device runs was withdrawn.
- `latest` is the release on offer; when nothing is on offer and the
  firmware is too old for a newer one, that one; else `null`. `permissions`
  are all it asks, `added_permissions` the ones the installed version does
  not have (ble.scan and ble.connect include ble.state; a plain `serial`
  covers every `serial:VID:PID`); the web page asks the user to confirm them
  before an install. `resources` are shown, not confirmed. `notes_url` is
  absolute: the page fetches the notes itself, the device never does.
- `reason` when nothing is offered: `up_to_date`, `needs_firmware` (with
  `needs_fw`, the firmware version the newest newer release needs),
  `not_listed` (this add-on is not in the list), `unknown_version` (the
  installed version does not parse as a version; `available` is `true` when
  a release is offered anyway), and without a list `no_list`, `no_manifest`
  or `not_https`.
- `updates_available`: installed add-ons with an offer. `installable` is
  `available` with a release behind it.
- `job` is `null` before the first job of this boot. It is the latest job:
  `active` is true while it runs, and a finished install stays there
  (`installed`, `failed`, `aborted`) until the next job. `state` is
  `checking` (a check's only state: `addon` and `version` empty),
  `downloading`, `verifying`, `installing`, `installed`, `failed`, `aborted`
  (a finished check is `null` again); `addon`, `version` (the release being
  installed) and `from` (the version it replaces); `received`, `total` (the
  listed size) and `pct` while downloading; `attempt` (1 to 3: transport
  failures are asked again); `error` and `detail` on `failed` and `aborted`; (2026-12-30: `aborted` with the detail `the WiCAN is restarting: try again after it is back` when a restart was decided before the package was written)
  `restart` (the request asked for one) and `restart_needed` (installed: the
  new files start after a restart).
- `last_result` (per installed add-on) is how its last install this boot
  ended (`from`, `to`, `state` installed, failed or aborted, `error`,
  `detail`, `time`), `null` when there was none. It lives in RAM.

## POST /api/addon_update/check

Body: none, or `{}`. Asks for a check of the list now.

- 202 `{"job_id":N,"state":"checking"}`; a check that already runs answers
  its own id. An install job running (even in its own `checking` step) is 409
  `busy`: a check never answers an install's id (2026-12-30). A check that waits
  in the queue is joined the same way, and a full queue is 409 `busy` (2026-12-30).
- 400 `bad_request` (a body that is not a JSON object);
  409 `busy` (another add-on update job runs), `busy_firmware`, `no_network`,
  `no_source` (no address to read the list from yet: the firmware updater has
  none wired and the setting `base_url` is empty), `not_https`.

The result is in the next `GET`: poll until `job` is `null`.

## POST /api/addon_update/install

Body: `{"id":"meshtastic","version":"0.1.5","confirm_permissions":["values.read"],
"restart":false,"allow_downgrade":false}`. Only `id` is required. Updates only
(the decision of 2026-12-30): the add-on must be installed; there is no
install of a new id.

- `version`: absent or `null` = the offered release (`installed[].latest`).
  A named older version needs `allow_downgrade:true` (a rollback); a withdrawn
  release is never installed.
- `confirm_permissions`: the permissions the user confirmed. They must equal,
  as a set (any order), the `added_permissions` of the release being installed
  (what the release asks for that the installed version does not have);
  nothing is needed when nothing is added.
- `restart:true`: the device restarts 1.5 s after the update installed (planned
  reason `addon_update`), so the new code starts. Without it the update waits
  for a restart.
- 202 `{"job_id":N,"state":"checking","addon":"meshtastic","version":"0.1.5","from":"0.1.4"}`.
  The same id (and version, when named) while its job runs answers 202 with
  THAT job (`state` is its state now). The version that is installed (or
  waits for its restart): 200 `{"already":true,"addon":...,"version":...}`.
- 400 `bad_request` with a sentence that names the field: `id` (1 to 15
  characters of a-z, 0-9 and _), `version` (like 0.1.5, 0.1.5-beta.2 or
  0.1.5-alfa.3), `confirm_permissions` (a list of at most 12 permission names
  of 1 to 31 characters), `restart` and `allow_downgrade` (true or false), or
  a body that is not a JSON object.
- 404: `unknown_addon` (the add-on is not installed here, or the release list
  does not have it), `unknown_version` (the list has no such version),
  `not_visible` (not on the device's channel), `yanked` (withdrawn).
- 409: `busy` (another add-on job runs), `busy_firmware` (a firmware job or
  an OTA upload), `no_network`, `cellular_blocked` (downloads wait for WiFi;
  no override), `no_source`, `not_https`, `no_list` (the repository has no
  add-on list), `no_manifest` (the list was not read: ask for a check),
  `up_to_date` (no newer release on the channel), `needs_firmware` (+
  `needs_fw`, the firmware the release needs), `downgrade` (an older version
  without `allow_downgrade`), `needs_confirm_permissions` (+ `added`: the
  permissions to confirm, as an array), `no_memory` (not enough PSRAM for the
  package: the largest free block must be its size + 256 KB),
  `insufficient_ram` (not enough internal RAM for the secure connection).
  Errors are `{"error":"<sentence>","code":"<code>"}`.

The job then runs by itself: poll `GET /api/addon_update` until `job.active`
is false. It reads the list again and judges the release again before it
downloads (a withdrawal or a changed permission list since the request ends it
`failed`), then downloads the package over WiFi into memory, checks its size
and sha256 against the list, and hands it to the add-on installer, which also
checks that the package is the release the list describes. `failed` carries
`error`: any code of the refusals above, `fetch_failed`, `http_<status>`,
`cert_expired`/`cert_future`/`cert_name`/`cert_untrusted`/`cert` (the
certificate was refused), `size_mismatch` (the size is not the listed one, or
the server's Content-Length is not; an answer with no Content-Length says in
`detail` that the server did not send the size), `sha256_mismatch`, `install_refused`
(the installer said no: `detail` has its sentence) or `package_mismatch`
(the package is not the release the list describes: another id, version or
permissions), `changed` (2026-12-30: the add-on's folder held another
version than the one the update started from when the swap came, a manual
install or an uninstall in between: nothing was overwritten),
`unknown_addon` (it was uninstalled after the request), `sha256_unavailable`,
`up_to_date` (it was installed in the meantime). The security log records the install as made by `addon_update`, via the device
(it is a job, not a request).

## POST /api/addon_update/abort

Body: none, or `{}`. Stops the install job before the package is written.

- 200 `{"aborted":true,"job_id":N}`: the job ends `aborted` within a moment
  (a download stops between two chunks or in the pause between attempts; a
  list read that is already running finishes first).
- 409 `no_job` (no install job runs), `too_late` (the package is being
  installed: it finishes).
- 400 `bad_request` for a body that is not a JSON object.

Going to sleep stops a job the same way before the package is written, and
waits for one that is already being written.
