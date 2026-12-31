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
 * @file addon_update.h
 * @brief Add-on updates pulled from the meatpi-devices add-on release list
 *        (2026-12-30; the design is `docs/addon_update_spec.md`, model
 *        components/fw_update).
 *
 * The device reads `<base_url><device_type>/addons/manifest.json` on a
 * schedule (and on request), tells which INSTALLED add-ons have a newer
 * release on its channel (a yanked release and one that needs a newer
 * firmware are never offered; a channel never offers a downgrade) and what
 * permissions that release would add. The list says nothing of add-ons the
 * device does not have: updates only. Nothing installs by itself: an
 * install is asked for (`addon_update_install`, the route or the `addonupd`
 * command) and runs as one job on the component's task (2026-12-30, phase
 * 3): the list read again, the package downloaded into PSRAM over WiFi,
 * its size and sha256 held against the list, then addon_manager's install
 * from a buffer, which also holds the package to the release the list
 * describes. A restart is still needed (or asked for with the install).
 * No list at the address (404) is `no_list`, not an error.
 *
 * It joins the boot through ext_manager (WICAN_EXTENSION, order 1010, after
 * addon_manager): main calls nothing of it but wires three providers
 * (`main_glue_wire_addon_update`). Without them it still runs: with no
 * source it reports `no_manifest` and asks nobody.
 *
 * Dependencies: addon_manager (the installed add-ons, the permission API,
 * the firmware rule), http_client_manager, settings_manager, log_manager,
 * http_server_manager, cmdline_manager, sleep_manager, dev_status_manager.
 * It does not depend on fw_update: the address, certificate set and channel
 * of the firmware updater come through a provider.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#include "addon_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADDON_UPDATE_CODE_LEN    32
#define ADDON_UPDATE_DETAIL_LEN  192
#define ADDON_UPDATE_ADDED_LEN   160
#define ADDON_UPDATE_SUMMARY_LEN 100
#define ADDON_UPDATE_NOTES_LEN   192
#define ADDON_UPDATE_PERMS_LEN   200
#define ADDON_UPDATE_URL_LEN     200

/** The task's job: a check, or an install. */
typedef enum
{
    ADDON_UPDATE_JOB_IDLE = 0,
    ADDON_UPDATE_JOB_CHECKING,
    ADDON_UPDATE_JOB_DOWNLOADING,   /* the install job's states (phase 3)   */
    ADDON_UPDATE_JOB_VERIFYING,
    ADDON_UPDATE_JOB_INSTALLING,
    ADDON_UPDATE_JOB_INSTALLED,
    ADDON_UPDATE_JOB_FAILED,
    ADDON_UPDATE_JOB_ABORTED,
} addon_update_job_state_t;

/** How the last install of an add-on ended (this boot, RAM only). */
typedef struct
{
    bool     valid;
    char     id[ADDON_ID_LEN];
    char     from[ADDON_VERSION_LEN];
    char     to[ADDON_VERSION_LEN];
    addon_update_job_state_t state;   /**< installed | failed | aborted        */
    char     error[ADDON_UPDATE_CODE_LEN];
    char     detail[ADDON_UPDATE_DETAIL_LEN];
    int64_t  time;                    /**< unix seconds, 0 without a clock     */
} addon_update_result_t;

/** One installed add-on against the list. */
typedef struct
{
    char     id[ADDON_ID_LEN];
    char     name[32];                  /**< the list's, else the id             */
    char     state[10];                 /**< running | disabled | ...            */
    char     installed[ADDON_VERSION_LEN];
    char     pending[ADDON_VERSION_LEN];/**< installed, starts after a restart   */
    bool     known;                     /**< the installed version is listed     */
    bool     installed_yanked;
    char     yank_reason[48];
    bool     have_latest;               /**< the offered release, else the newest
                                             one the firmware is too old for     */
    char     latest_version[ADDON_VERSION_LEN];
    char     latest_date[11];
    char     latest_summary[ADDON_UPDATE_SUMMARY_LEN];
    uint32_t latest_size;
    char     latest_notes_url[ADDON_UPDATE_NOTES_LEN]; /**< absolute, "" none    */
    char     latest_min_fw[24];
    char     latest_permissions[ADDON_UPDATE_PERMS_LEN]; /**< comma separated    */
    uint16_t latest_psram_kb;
    uint32_t latest_sd_kb;
    char     latest_cpu[8];
    bool     available;                 /**< a release to offer                  */
    bool     installable;
    char     reason[ADDON_UPDATE_CODE_LEN]; /**< "" | up_to_date | needs_firmware |
                                             not_listed | unknown_version |
                                             no_list | no_manifest | not_https  */
    char     needs_fw[24];
    uint8_t  added_count;               /**< permissions the offer adds          */
    char     added_permissions[128];    /**< comma separated                     */
    addon_update_result_t last_result;  /**< .valid false: none this boot        */
} addon_update_item_t;

/** The snapshot GET /api/addon_update renders (addon_update/HTTP_API.md). */
typedef struct
{
    bool     enabled;
    char     channel[8];
    char     channel_from[10];          /**< own | firmware | default            */
    char     list_url[ADDON_UPDATE_URL_LEN]; /**< "" without a source            */
    char     list_state[12];            /**< never | ok | no_list | error | not_https */
    uint32_t list_dropped;              /**< releases the parse left out         */
    uint32_t list_addons;               /**< add-ons in the list                 */
    char     cellular_policy[12];       /**< wifi_only                           */
    char     uplink[16];
    bool     is_cellular;
    bool     busy_firmware;             /**< a firmware job or upload runs       */
    bool     checked;
    int64_t  check_time;                /**< unix seconds, 0 without a clock     */
    bool     check_ok;
    char     check_error[ADDON_UPDATE_CODE_LEN];
    bool     etag_hit;
    uint32_t check_age_s;
    int32_t  next_in_s;                 /**< -1 = no scheduled check             */
    uint32_t checks;
    uint8_t  updates_available;         /**< installed add-ons with an offer     */
    uint8_t  n_installed;
    addon_update_item_t installed[ADDON_MAX];
    /* the job */
    bool     job_active;
    uint32_t job_id;
    addon_update_job_state_t job_state;
    char     job_addon[ADDON_ID_LEN];
    char     job_version[ADDON_VERSION_LEN];
    char     job_from[ADDON_VERSION_LEN];  /**< the version it replaces          */
    bool     job_restart;                  /**< restart:true was asked for       */
    uint32_t job_received;
    uint32_t job_total;
    uint8_t  job_attempt;
    char     job_error[ADDON_UPDATE_CODE_LEN];
    char     job_detail[ADDON_UPDATE_DETAIL_LEN];
    bool     job_restart_needed;
} addon_update_status_t;

/** Log and settings descriptors, the HTTP routes. No network. Idempotent. */
esp_err_t addon_update_init(void);

/** The task: the first check 150 s after the network is up (after
 *  fw_update's 90 s), then every `check_interval_h` +-10 %. */
esp_err_t addon_update_start(void);

/** Parks the task (the sleep prepare hook). */
esp_err_t addon_update_stop(void);

/** An install job is writing the package (2026-12-30, state `installing`): the
 *  composition root's restart hold waits for it. Any task. */
bool addon_update_installing(void);

/**
 * Ask for a check of the list now. ESP_OK: queued, or a check is running (its
 * id; an install job running is `busy`, 2026-12-30). Refusals (@p why,
 * ADDON_UPDATE_CODE_LEN, nullable): ESP_ERR_INVALID_STATE
 * `busy` (another job runs) or not started; ESP_ERR_NOT_ALLOWED `busy_firmware`
 * (a firmware job or upload runs), `no_network`, `no_source` (no address to
 * ask), `not_https` (the address is plain http); ESP_ERR_NO_MEM when the
 * queue is full.
 */
esp_err_t addon_update_check_now(uint32_t *job_id, char *why);

/** @name An install request's flags */
/**@{*/
#define ADDON_UPDATE_FLAG_RESTART   (1u << 0)  /**< restart 1.5 s after it installed */
#define ADDON_UPDATE_FLAG_DOWNGRADE (1u << 1)  /**< a named older version is allowed */
/**@}*/

/** What an accepted install request answers. */
typedef struct
{
    uint32_t job_id;
    char     addon[ADDON_ID_LEN];
    char     version[ADDON_VERSION_LEN];   /**< the release that will install   */
    char     from[ADDON_VERSION_LEN];      /**< the version it replaces         */
    bool     already;                      /**< that version is installed: no job */
    bool     same_job;                     /**< the request's job was running   */
    addon_update_job_state_t state;        /**< the job's state now             */
    char     needs_fw[24];                 /**< with the refusal needs_firmware */
    char     added[ADDON_UPDATE_ADDED_LEN];/**< with needs_confirm_permissions:
                                                the permissions to confirm      */
} addon_update_install_t;

/**
 * Ask for an update of an INSTALLED add-on (there is no catalog: an id that
 * is not installed is `unknown_addon`). @p version NULL or "" = the offered
 * release; a named older one needs ADDON_UPDATE_FLAG_DOWNGRADE.
 * @p confirm_csv are the permission names the user confirmed, comma
 * separated: they must equal, as a set, what the release adds to what the
 * installed version has (NULL = none). ESP_OK: the job is queued (or is
 * already running for this id and version: its id), or @p out->already says
 * the version is installed. ESP_ERR_NOT_ALLOWED: refused, @p why (code len)
 * holds the code (`busy`, `busy_firmware`, `no_network`, `cellular_blocked`,
 * `no_source`, `not_https`, `no_list`, `no_manifest`, `unknown_addon`,
 * `unknown_version`, `not_visible`, `yanked`, `up_to_date`, `needs_firmware`
 * (+ out->needs_fw), `needs_confirm_permissions` (+ out->added), `downgrade`,
 * `no_memory`, `insufficient_ram`); ESP_ERR_INVALID_ARG a bad id;
 * ESP_ERR_NO_MEM the queue was full. Any task but the component's.
 */
esp_err_t addon_update_install(const char *id, const char *version,
                               const char *confirm_csv, uint32_t flags,
                               addon_update_install_t *out, char *why);

/** Stop the install job: ESP_OK (it ends `aborted`), ESP_ERR_NOT_FOUND
 *  `no_job`, ESP_ERR_INVALID_STATE `too_late` (the package is being
 *  installed). @p why nullable. */
esp_err_t addon_update_abort(uint32_t *job_id, char *why);

/** The snapshot (about 10 KB: keep it off task stacks). RAM only. */
esp_err_t addon_update_status(addon_update_status_t *out);

/** Set when the list or a job changes (one consumer: the HA glue, later). */
typedef void (*addon_update_event_cb_t)(const addon_update_status_t *st);
esp_err_t addon_update_set_event_cb(addon_update_event_cb_t cb);

/* ---- the providers main wires (main_glue_addon.c) --------------------------- */

/** What the firmware updater applies: its address, certificate set and
 *  channel. Strings may be empty. Return false when there is none. */
typedef struct
{
    char base_url[129];
    char cert_set[25];
    char channel[8];            /**< stable | beta | alfa                     */
} addon_update_source_t;
typedef bool (*addon_update_source_fn)(addon_update_source_t *out);
esp_err_t addon_update_set_source_provider(addon_update_source_fn fn);

/** The uplink word and whether it costs mobile data. */
typedef const char *(*addon_update_uplink_fn)(bool *is_cellular);
esp_err_t addon_update_set_uplink_provider(addon_update_uplink_fn fn);

/** Whether a firmware job or an OTA upload runs: an add-on job waits. */
typedef bool (*addon_update_busy_fn)(void);
esp_err_t addon_update_set_busy_provider(addon_update_busy_fn fn);

/**
 * What the HA push says (2026-12-30; wired by main through
 * ha_webhooks_set_addon_provider): @p available is true when an installed
 * add-on has an update to install, @p count how many, @p names their ids and
 * versions ("meshtastic 0.1.5, ridgid 0.1.1", cut to @p cap with ", +N").
 * Only installed add-ons count. `enabled:false` answers true with false / 0 /
 * "". Returns false before the component is initialised. RAM only; one
 * caller at a time (the HA poster task).
 */
bool addon_update_ha_summary(bool *available, int *count, char *names, size_t cap);

/** The `addonupd` command: called by on_apply when `cli` is true. */
esp_err_t addon_update_register_cli(void);

#ifdef __cplusplus
}
#endif
