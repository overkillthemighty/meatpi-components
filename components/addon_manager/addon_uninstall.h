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
 * @file addon_uninstall.h
 * @brief Internal (2026-12-18): settings on install and uninstall, and the
 *        engine's own calls that go with them (the removal of one add-on,
 *        its state change, the recovery hold, the `addon.stopped` event).
 *        Split from addon_manager_private.h to keep that file under 700
 *        lines.
 */
#pragma once

#include "addon_manager_private.h"

/* ---- settings on install and uninstall (2026-12-18) ------------------- */

struct httpd_req;

/** What a request to /api/addons/<id>... asks for. */
typedef enum
{
    ADDON_ROUTE_BAD = 0,        /* not a route of ours                    */
    ADDON_ROUTE_UNINSTALL,      /* /api/addons/<id>                       */
    ADDON_ROUTE_SETTINGS,       /* /api/addons/<id>/settings              */
    ADDON_ROUTE_DISABLE,        /* /api/addons/<id>/disable (2026-12-24)    */
    ADDON_ROUTE_ENABLE,         /* /api/addons/<id>/enable                   */
    ADDON_ROUTE_UI,             /* /api/addons/<id>/ui (2026-12-28, GET)     */
    ADDON_ROUTE_INSTALL,        /* /api/addons/install (2026-12-29, POST)   */
    ADDON_ROUTE_RESTART,        /* /api/addons/<id>/restart (2026-12-29, POST) */
    ADDON_ROUTE_FIND,           /* /api/addons/<id>/find (2026-12-31, the device picker:
                                   POST, GET, DELETE)                     */
} addon_route_t;

typedef enum
{
    ADDON_SETTINGS_NONE = 0,    /* missing, or another value: refused     */
    ADDON_SETTINGS_KEEP,
    ADDON_SETTINGS_DELETE,
} addon_settings_mode_t;

/* the sentences of the refusals (400, 404, 409), word for word */
#define ADDON_ERR_SETTINGS \
    "settings must be keep or delete (keep saves the add-on's settings for " \
    "a later install, delete removes them)"
#define ADDON_ERR_ID     "id must be 1 to 15 of a-z, 0-9 and _"
#define ADDON_ERR_NO_ADDON "no add-on with this id"
#define ADDON_ERR_NO_SETTINGS "no saved settings for this add-on"
#define ADDON_ERR_INSTALLED \
    "the add-on is installed: uninstall it before deleting its settings"

/* the settings page's ui.json (2026-12-28, addon_ui.c): at most the
   setting `ui_max_kb` (section `addons`, 2026-12-29) */
#define ADDON_UI_KB_DEFAULT 16
#define ADDON_UI_KB_MIN     4
#define ADDON_UI_KB_MAX     64
#define ADDON_UI_MAX (ADDON_UI_KB_DEFAULT * 1024)
#define ADDON_UI_FILE "ui.json"
#define ADDON_ERR_UI_NONE "this add-on has no ui.json"
#define ADDON_ERR_UI_BIG \
    "ui.json is larger than the setting ui_max_kb (section addons) allows"

/* addon_settings_check.c (pure) */

/** What GET /api/addons/<id>/ui answers (2026-12-28): the add-on's folder
 *  (@p folder), its ui.json (@p file), the file's @p size and the cap in
 *  bytes (@p max). @return 0
 *  when the file is to be sent; else the status (404 or 413) and, in
 *  @p sentence, the refusal's text (ADDON_ERR_NO_ADDON, ADDON_ERR_UI_NONE,
 *  ADDON_ERR_UI_BIG). */
int addon_ui_verdict(bool folder, bool file, size_t size, size_t max,
                     const char **sentence);

/** Split @p uri (`/api/addons/<id>[/settings][?query]`): the id into
 *  @p id (@p cap bytes), the text after `?` into @p query (a pointer into
 *  @p uri, "" when none). The id is not judged here (addon_id_ok()). */
addon_route_t addon_route_parse(const char *uri, char *id, size_t cap,
                                const char **query);

/** The `settings=keep|delete` of @p query. @return NULL, or the 400
 *  sentence (ADDON_ERR_SETTINGS); @p mode is ADDON_SETTINGS_NONE then. */
const char *addon_uninstall_query(const char *query,
                                  addon_settings_mode_t *mode);

/** Of the stored section names @p sections, the indexes (into @p out, at
 *  most @p max) of those named `addon_<id>` with a valid id and no
 *  folder @p folders named <id>. @return how many. */
size_t addon_leftover_pick(const char *const *sections, size_t n_sections,
                           const char *const *folders, size_t n_folders,
                           size_t *out, size_t max);

/** One repaired item of a stored section: its key and why (a sentence). */
typedef void (*addon_repair_note_t)(void *ctx, const char *key,
                                    const char *why);

/** A stored settings object @p stored against the manifest's settings
 *  @p h: a key it does not declare is dropped, a value of the wrong type
 *  or out of range goes back to its default, @p note says each one.
 *  @return how many items it changed. */
int addon_settings_repair(const addon_hooks_t *h, struct cJSON *stored,
                          addon_repair_note_t note, void *ctx);

/* addon_uninstall.c */

/** A saved section no folder explains (GET /api/addons). */
typedef struct
{
    char     id[ADDON_ID_LEN];
    uint32_t bytes;
} addon_leftover_t;

/** The leftovers, at most @p max. @return how many. */
size_t addon_leftovers(addon_leftover_t *out, size_t max);

/** `"leftover_settings":[{"id":...,"bytes":n},...]` into @p buf. */
size_t addon_leftovers_json(char *buf, size_t cap);

/** POST /api/addons/install: a .wca package (addon_install.c). */
esp_err_t addon_install_handler(struct httpd_req *req);

/** Boot, before the folder scan: finish or undo an interrupted install
 *  (addon_install.c). */
void addon_install_recover(void);

/** An install is running (addon_install.c, 2026-12-29): an uninstall of
 *  any add-on answers 409 then. */
bool addon_install_busy(void);

/** An upgrade replaced add-on @p id's folder with @p version: its slot is
 *  not started again on the new files, until a restart (addon_install.c). */
void addon_slot_replaced(const char *id, const char *version);

/** The version @p id's slot runs now, into @p out (2026-12-29): after an
 *  upgrade the folder holds the new files but the slot runs the old ones
 *  until the restart, and an install's "from" names what runs. false: no
 *  slot has it (copied under addon_lock; addon_install_recover.c). */
bool addon_slot_version(const char *id, char *out, size_t cap);

/** If @p s's folder was replaced: it is set stopped with the sentence and
 *  no restart planned. @return true then (addon_restart.c, addon_run). */
bool addon_park_replaced(addon_slot_t *s);

/** GET /api/addons/<id>/ui: streams ui.json (addon_ui.c). */
esp_err_t addon_ui_handler(struct httpd_req *req);

/** DELETE /api/addons/<id>[/settings] (the route is registered by
 *  addon_http_register()). */
esp_err_t addon_delete_handler(struct httpd_req *req);

/** on_stored of an add-on's settings descriptor (addon_settings.c). */
int addon_settings_stored(const char *name, struct cJSON *stored);

/** The JSON answer helpers of the add-on routes (addon_uninstall.c): the
 *  body is @p a + @p id + @p b, the status like "409 Conflict". */
esp_err_t addon_send_json(struct httpd_req *req, const char *status,
                          const char *a, const char *id, const char *b);
esp_err_t addon_send_error(struct httpd_req *req, const char *status,
                           const char *sentence);

/** The engine stops add-on @p slot and marks it removed (addon_manager.c):
 *  any task but addon_run's; waits for it (9 s at worst: 3 to queue, 6 to
 *  finish). ESP_ERR_INVALID_STATE while another removal runs,
 *  ESP_ERR_TIMEOUT when it was queued but did not finish, ESP_FAIL when it
 *  never was queued (nothing will run). */
esp_err_t addon_manager_remove(uint8_t slot);

/** The `addon.stopped` source, declared at init; its event (addon_events.c). */
void addon_declare_stopped_source(void);
void addon_publish_stopped(const addon_slot_t *s);

/** Change @p s's state under the lock (addon_manager.c). */
void addon_set_state(addon_slot_t *s, addon_state_t st, addon_reason_t why,
                     const char *detail);

/** Start add-on @p s: its main file into a new VM (addon_load.c, addon_run
 *  only). A failure is a crash or the state invalid. */
void addon_start_one(addon_slot_t *s);

/** Accept or refuse the add-on in folder `s->dir` at boot (addon_load.c):
 *  its manifest, its registrations, and its flag file (a disabled add-on
 *  has its settings registered and nothing else). */
void addon_read_manifest(addon_slot_t *s);

/** Recovery mode holds every loaded add-on (addon_list.c).
 *  @return true when it does. */
bool addon_held_in_recovery(void);

/** Remove /sd/addons/<id>/ with its files (2026-12-30; addon_sd.c): the
 *  `sd` data of an uninstall with settings=delete. @p files gets the
 *  files removed. ESP_OK, ESP_ERR_NOT_FOUND (it had none),
 *  ESP_ERR_INVALID_STATE (the card is not mounted: the folder stays),
 *  ESP_ERR_INVALID_ARG (not an id), ESP_FAIL. */
esp_err_t addon_sd_drop_folder(const char *id, uint32_t *files);
