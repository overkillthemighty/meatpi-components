/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file addon_disable.h
 * @brief Internal (2026-12-24): disable and enable an add-on, and the
 *        engine's own disable after repeated crashes.
 *
 * A disabled add-on stays installed (its files and saved settings are
 * kept) and is not started at boot. The flag is a small file in its
 * folder, /data/addons/<id>/disabled: it goes with the folder on an
 * uninstall, a reinstall starts clean, and no second list has to be kept
 * in step with the folders. Its lines: `by=user|crashes`, `crashes=<n>`,
 * `streak=<n>`, `reason=<name>`, `detail=<text>` (the last crash, kept for the page).
 *
 * The pure half (addon_disable_core.c) is host-tested: the crash streak,
 * the flag's text, the plan of a POST and its JSON, the audit details.
 * The glue is addon_disable.c.
 */
#pragma once

#include "addon_uninstall.h"

/* ---- the setting `auto_disable_crashes` (section `addons`) ---------- */

#define ADDON_AUTO_DISABLE_DEFAULT 3    /* 0 = the engine never does it    */
#define ADDON_AUTO_DISABLE_MAX     20

/** The flag file's name in an add-on's folder. */
#define ADDON_FLAG_FILE "disabled"

/* the sentences of the refusals (404, 409, 500), word for word */
#define ADDON_ERR_REMOVED \
    "the add-on is uninstalled: it is gone after the next restart"
#define ADDON_ERR_BUSY \
    "another add-on is being uninstalled, disabled or restarted: try again"
#define ADDON_ERR_FILES_BUSY \
    "the add-ons' files are in use (an add-on is starting or being changed): " \
    "try again in a few seconds"
#define ADDON_ERR_REFUSED \
    "the add-on was refused at start, so there is nothing to disable"
#define ADDON_ERR_STOP \
    "the add-on did not stop in time, but it stays off after a restart"
#define ADDON_ERR_FLAG_WRITE \
    "the disabled flag could not be saved, so the add-on was not disabled: try again"
#define ADDON_ERR_GOING_OFF "the add-on is being disabled: try again"
#define ADDON_ERR_NOT_QUEUED \
    "the add-on could not be asked to stop, so it was not disabled: try again"
#define ADDON_ERR_FLAG_CLEAR \
    "the add-on's disabled flag could not be removed, so it was not enabled: " \
    "try again"

/* ---- addon_disable_core.c (pure) ------------------------------------- */

/** One crash of an add-on at @p now_ms. @return true when it is the
 *  @p limit-th in a row (the add-on is to be disabled); never when
 *  @p limit is 0. A crash ADDON_STREAK_RESET_MS or more after the one
 *  before starts the count at 1: the add-on ran that long without one. */
bool addon_streak_crash(addon_streak_t *st, int64_t now_ms, int limit);

/** What a crash leads to (2026-12-24): the add-on starts again in 10 s, or
 *  stops until the next boot (the old limit: three crashes within 10
 *  minutes), or is disabled for good (@p limit crashes in a row). With a
 *  @p limit above 0 the lasting disable REPLACES the old limit, so any
 *  limit from 1 to 20 is reached; with 0 only the old limit acts. */
typedef enum
{
    ADDON_CRASH_RESTART,
    ADDON_CRASH_STOP_UNTIL_BOOT,
    ADDON_CRASH_DISABLE,
} addon_crash_verdict_t;

addon_crash_verdict_t addon_crash_judge(addon_crashes_t *c, addon_streak_t *st,
                                        int64_t now_ms, int limit);

/** What the flag file says. */
typedef struct
{
    addon_off_by_t by;
    uint16_t       crashes;     /* the add-on's crashes since boot, when set */
    uint8_t        streak;      /* the crashes in a row that tripped it    */
    addon_reason_t reason;      /* the last crash's, or ADDON_REASON_NONE  */
    char           detail[ADDON_DETAIL_LEN];
} addon_flag_t;

#define ADDON_FLAG_MAX 192      /* bytes of a flag file, the NUL included  */

/** The flag's text into @p buf. @return its length, 0 when @p cap is too
 *  small. Control characters of the detail become spaces. */
size_t addon_flag_format(const addon_flag_t *f, char *buf, size_t cap);

/** Read a flag's text. Never fails: a file that is empty or not ours still
 *  means "off", by the user, with no reason. */
void addon_flag_parse(const char *text, size_t len, addon_flag_t *out);

/** The reason named @p name (as addon_reason_name() spells it), or
 *  ADDON_REASON_NONE. */
addon_reason_t addon_reason_from_name(const char *name);

/** Does a stop for @p why count as a crash (2026-12-30)? false for
 *  ADDON_REASON_NO_PSRAM: the start was refused for want of free PSRAM
 *  before the add-on's code ran; it is tried again after 10 s but never
 *  adds to auto_disable_crashes (addon_core.c). */
bool addon_reason_is_crash(addon_reason_t why);

/** "user" or "crashes" ("" for ADDON_OFF_NONE). */
const char *addon_off_by_name(addon_off_by_t by);

typedef enum
{
    ADDON_OP_DISABLE,
    ADDON_OP_ENABLE,
} addon_op_t;

typedef struct
{
    int         status;         /* 200, 404 or 409                         */
    const char *error;          /* the sentence, NULL for 200              */
    bool        stop;           /* its VM runs (or waits to restart): stop it */
    bool        persist;        /* the flag file is written (disable) or
                                   removed (enable), the state changes     */
    bool        restart_needed; /* enable: it starts after a restart       */
} addon_op_plan_t;

/** What POST /api/addons/<id>/disable or /enable does for an add-on that
 *  is @p found, in state @p st, with its flag file written or not
 *  (@p saved), while an uninstall or disable is under way (@p busy), and an enable while the
 *  add-on is just being disabled (@p going_off: it runs, its off flag is set). */
addon_op_plan_t addon_op_plan(addon_op_t op, bool found, addon_state_t st,
                              bool saved, bool busy, bool going_off);

/** The 200 answer: {"id":..,"state":..} and, when @p restart is 0 or 1,
 *  ,"restart_needed":false|true. @return its length (0: did not fit). */
size_t addon_op_json(char *buf, size_t cap, const char *id,
                     addon_state_t st, int restart);

typedef enum
{
    ADDON_AUDIT_DISABLED,       /* by a user                               */
    ADDON_AUDIT_ENABLED,
    ADDON_AUDIT_AUTO_DISABLED,  /* by the engine, after crashes            */
    ADDON_AUDIT_UNINSTALLED,
    ADDON_AUDIT_PARTLY_REMOVED, /* files gone, its settings or a file stayed */
    ADDON_AUDIT_DISABLE_UNSAVED, /* stopped, the flag was not written       */
    ADDON_AUDIT_AUTO_UNSAVED,   /* the engine's disable, flag not written    */
    ADDON_AUDIT_RESTARTED,      /* 2026-12-29: one add-on restarted by a user */
    ADDON_AUDIT_RESTART_FAILED, /* stopped by that restart, not started again */
} addon_audit_t;

/** The detail of a SECURITY_LOG_ADDON_STATE record: `<id> <what>`.
 *  @return its length (cut to fit @p cap). */
size_t addon_state_detail(char *buf, size_t cap, const char *id,
                          addon_audit_t what);

/* ---- addon_disable.c ------------------------------------------------- */

struct httpd_req;

/** The crash count at which the engine disables an add-on (0: never). */
int addon_auto_limit(void);

/** The cap on an add-on's ui.json in bytes (the setting `ui_max_kb`). */
size_t addon_ui_max(void);

/** The `addons` settings section; at init. */
esp_err_t addon_disable_register_settings(void);

/** Boot: add-on @p s has a flag file? Fills its off_by, crash count,
 *  reason and detail from it. The state is not changed here. */
bool addon_off_load(addon_slot_t *s);

/** Write @p s's flag file (by, crash count, reason, detail from the
 *  slot); sets off_saved. */
esp_err_t addon_off_save(addon_slot_t *s);

/** A record in the security log (not blocking). @p req: the HTTP request
 *  (its peer is the record's who, 2026-12-29), or NULL for the device. */
void addon_off_audit(const char *id, addon_audit_t what, struct httpd_req *req);

/** The engine disables @p s for good after repeated crashes (addon_run). */
void addon_auto_disable(addon_slot_t *s);

/** POST /api/addons/<id>/disable and /enable. */
esp_err_t addon_toggle_handler(struct httpd_req *req);

/** The engine stops add-on @p slot and marks it disabled by the user
 *  (addon_manager.c): same rules as addon_manager_remove(). */
esp_err_t addon_manager_disable(uint8_t slot);

/** An uninstall or a disable is under way (addon_manager.c). */
bool addon_manager_busy(void);

/** The folder lock (2026-12-29): one recursive mutex for every writer of
 *  /data/addons/<id>/ (the install's copy and renames, the uninstall's
 *  removal, the disabled flag, kv.json). The addon_run task also holds it
 *  across an add-on's start (the replaced check and the file reads, so the
 *  start may take a few seconds of untrusted code under it). Never held
 *  while waiting for the addon_run task or for an HTTP body: the task takes
 *  it too, so a holder that waited for the task would deadlock. HTTP
 *  handlers use the trylock and answer 409 ADDON_ERR_FILES_BUSY (the
 *  install retries for 5 s); the task and the auto-disable take it
 *  blocking, and so does a disable's rollback (bounded by a start). Before
 *  addon_manager_init() creates it, all three succeed at once. */
void addon_folder_lock(void);
bool addon_folder_trylock(void);
void addon_folder_unlock(void);

/** With the folder lock held (2026-12-29): the add-on's folder has its
 *  manifest.json. A writer into a folder without one (an uninstall or a
 *  failed put-back took it) would recreate the folder with a kv.json or a
 *  disabled flag in it, so it does not write; one W line per slot. */
bool addon_folder_has_manifest(addon_slot_t *s);

/** Enable: a disabled add-on is marked enabled, to start after a restart
 *  (any task). */
void addon_manager_enabled(addon_slot_t *s);
