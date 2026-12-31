# addon_update host suite

Covers the PURE core only (`addon_update_core.c`, `addon_update_list.c`,
`addon_update_install_core.c`)
with addon_manager's real permission API and firmware rule compiled in
(`addon_perm.c`, `addon_perm_core.c`, `addon_wca_check.c`); no IDF glue, no
network. Under AddressSanitizer and UndefinedBehaviorSanitizer.

- the version grammar (strict: leading zeros, a missing patch, the `v`, a
  fourth number, `rc`, `alpha`, a number over 65535, build tails refused)
  and the order (`0.1.5-alfa.2 < -alfa.10 < -beta.1 < 0.1.5 < 0.1.6-alfa.1`,
  numbers not text), channel words and visibility;
- the https and base-URL rules (a 128 character base is the longest), the
  list's address `<base><device_type>/addons/manifest.json` and the notes
  address (relative, absolute https, none, cut);
- the source: no provider, the firmware updater's address and channel, an
  own address with its own certificate set, an own channel either way, an
  unusable address, plain http carried and flagged;
- how a check ends: success, 404 = `no_list` with ok, `not_https`, every
  error code kept as it is; the parse codes;
- permission-name sets (the confirm check: same set in any order, a name
  twice once, a prefix is not a match) and the HA summary text (every size
  of buffer, `, +N`, `+N` alone, two digit counts);
- the list's parse: the worked example read back field by field, unknown
  keys at every level, every refusal of the document with its code and
  sentence, one malformed release dropped at a time (http, `ftp`, upper
  case or too long address, size 0, negative, fractional, over 204800, a
  string, a short, upper case or non-hex sha256, a missing package, the
  version grammar and the 15 character limit, the channel, `min_fw`, a
  `yanked` that is not a boolean), the permission rules (an unknown name, a
  fifth `serial` id, a name of 32 characters, a non-string, 13 names; 12
  are the most), the id rules and a repeated id, a version listed twice, the
  text fields (controls, UTF-8 cut between characters, a plain http
  homepage), the order, and the bounds: exactly 48 KB read and one byte more
  refused, 33 add-ons, 9 releases, 72 releases cut to 64, a refusal leaving
  nothing behind;
- the selection: each row of the table (newer, up to date, unknown version,
  needs firmware with `needs_fw`, not listed), the newest visible release
  per channel, a withdrawn release skipped, `min_fw` against beta builds
  with the real rule, the installed version's own flags (known, withdrawn),
  no downgrade, an unreadable installed version, a newest release blocked
  by the firmware with an older one offered.

- the install's pure half (`test_install.c`, 10 tests, 2026-12-30): the
  resolve of a request (the offered release, `up_to_date`, `needs_firmware`
  with `needs_fw` for the offer, a named release and a rollback target, a
  named newer release, `unknown_version`, `not_visible`, `yanked` (also as a
  rollback target), `downgrade` with and without `allow_downgrade`, a
  pre-release older than its release, an installed version that does not
  parse, `already`, `unknown_addon` for an id that is not installed or not
  listed or no list at all) with each code's HTTP status; the permission
  confirm (nothing added, fewer permissions, the set in any order, a name
  twice, a stale confirm, a confirm for what is not added, the implications
  of ble.scan and `serial`); the memory bounds to the byte (size + 256 KB, 24
  KB and 8 KB, Content-Length one more, one less, unknown); the digest (the
  known SHA-256 of "abc", the size judged before the digest, upper case
  refused); which failures are asked again; addon_manager's real refusal
  sentences named `package_mismatch` or `install_refused`; the sentence and
  status of every code and the 400 sentences that name their field; the id,
  version and permission-name rules of the body.
- the job's decisions (`test_job.c`, 7 tests, 2026-12-30, from the review of
  the install job): a check request beside no job, a check and an install (an
  install is `busy` in every state); a command taken while stopping (only an
  install of its own job ends it); the code after resolving again
  (`unknown_addon` for an uninstalled add-on); what a download attempt leads
  to (retry, abort in the pause, the last attempt, final codes); the
  Content-Length detail (none sent, a number, 0, over 4 GB, a short buffer);
  the list swap (a refused list leaves the good one, in each refusal);
  `changed` from addon_manager's real sentence with its text and status 409.

Run: `bash tools/run_host_tests.sh addon_update`.
Expected: Unity `50 Tests 0 Failures 0 Ignored`.
