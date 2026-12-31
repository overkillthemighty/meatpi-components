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
 * device does not have: updates only. Nothing installs by itself, and in
 * this phase nothing installs at all (the install job is the next phase).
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

#define ADDON_UPDATE_CODE_LEN    24
#define ADDON_UPDATE_DETAIL_LEN  96
#define ADDON_UPDATE_SUMMARY_LEN 100
#define ADDON_UPDATE_NOTES_LEN   192
#define ADDON_UPDATE_PERMS_LEN   200
#define ADDON_UPDATE_URL_LEN     200

/** The task's job (this phase: a check only). */
typedef enum
{
    ADDON_UPDATE_JOB_IDLE = 0,
    ADDON_UPDATE_JOB_CHECKING,
    ADDON_UPDATE_JOB_DOWNLOADING,   /* the install job's states: next phase */
    ADDON_UPDATE_JOB_VERIFYING,
    ADDON_UPDATE_JOB_INSTALLING,
    ADDON_UPDATE_JOB_INSTALLED,
    ADDON_UPDATE_JOB_FAILED,
    ADDON_UPDATE_JOB_ABORTED,
} addon_update_job_state_t;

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

/**
 * Ask for a check of the list now. ESP_OK: queued, or one is running (its
 * id). Refusals (@p why, ADDON_UPDATE_CODE_LEN, nullable): ESP_ERR_INVALID_STATE
 * `busy` (another job runs) or not started; ESP_ERR_NOT_ALLOWED `busy_firmware`
 * (a firmware job or upload runs), `no_network`, `no_source` (no address to
 * ask), `not_https` (the address is plain http); ESP_ERR_NO_MEM when the
 * queue is full.
 */
esp_err_t addon_update_check_now(uint32_t *job_id, char *why);

/** The snapshot (about 7 KB: keep it off task stacks). RAM only. */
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

/** The `addonupd` command: called by on_apply when `cli` is true. */
esp_err_t addon_update_register_cli(void);

#ifdef __cplusplus
}
#endif
