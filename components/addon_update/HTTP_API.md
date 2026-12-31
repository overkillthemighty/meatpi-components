# addon_update: HTTP API reference

> Implemented 2026-12-30 (`addon_update_http.c`, own routes; phase 2: the
> snapshot and the check; the install and abort routes arrive with the
> install job). Conventions: `components/HTTP_API.md` section 1. The same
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
   "added_permissions":["values.read"],"last_result":null}],
 "job":null}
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
- `job` is `null` while nothing runs. Phase 2 has only the check
  (`state` `checking`, `addon` and `version` empty); the install job's states
  (`downloading`, `verifying`, `installing`, `installed`, `failed`, `aborted`
  and `received`, `total`, `pct`, `attempt`, `detail`, `restart_needed`) come
  with it. `last_result` (per add-on, the last install) is `null` until then.

## POST /api/addon_update/check

Body: none, or `{}`. Asks for a check of the list now.

- 202 `{"job_id":N,"state":"checking"}`; a check that already runs answers
  its own id.
- 400 `bad_request` (a body that is not a JSON object);
  409 `busy` (another add-on update job runs), `busy_firmware`, `no_network`,
  `no_source` (no address to read the list from yet: the firmware updater has
  none wired and the setting `base_url` is empty), `not_https`.

The result is in the next `GET`: poll until `job` is `null`.

Not registered yet (the install job): `POST /api/addon_update/install` and
`/abort`.
