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
 * @file addon_update_private.h
 * @brief Internal contract between addon_update's translation units: the
 *        boot-applied settings, the engine's one state object and its
 *        helpers (addon_update.c), the check runner (addon_update_check.c),
 *        the fetch path, the status builder and the routes.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "sdkconfig.h"

#include "addon_update.h"
#include "addon_update_core.h"
#include "http_client_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADU_TAG "addon_update"

#define ADU_TASK_STACK       12288   /* PSRAM: the TLS handshake and the parse   */
#define ADU_TASK_PRIO        4
#define ADU_FIRST_CHECK_S    150     /* fw_update asks at 90 s                   */
#define ADU_RETRY_BUSY_S     300     /* a scheduled check that found a firmware job */
#define ADU_RETRY_FAIL_S     (30 * 60)
#define ADU_HOLD_MINUTES     10
#define ADU_HOLD_RENEW_US    (5LL * 60 * 1000000)
#define ADU_DL_ATTEMPTS      3       /* a package download: transport failures    */
#define ADU_DL_RETRY_MS      3000
#define ADU_DL_TIMEOUT_MS    20000
#define ADU_STOP_WAIT_MS     20000   /* the sleep stop waits for a package being written */
#define ADU_RESTART_DELAY_MS 1500    /* restart:true, after `installed`           */

/* ---- settings (addon_update_settings.c) -------------------------------------- */

typedef struct
{
    bool     enabled;           /**< the scheduled check                         */
    int      channel;           /**< ADU_CH_*, -1 = the firmware updater's       */
    uint32_t check_interval_h;  /**< 1..168                                      */
    char     base_url[ADU_BASE_URL_LEN];  /**< "" = the firmware updater's       */
    char     cert_set[ADU_CERT_LEN];
} adu_config_t;

esp_err_t adu_settings_register(void);
const adu_config_t *adu_settings_config(void);
bool adu_settings_is_configured(void);

/* ---- the fetch path (addon_update_fetch.c) ------------------------------------ */

typedef struct
{
    int    status;        /**< the final HTTP status, -1 transport                */
    bool   etag_hit;      /**< 304: the cached view stands                        */
    char   etag[64];
    char  *body;          /**< PSRAM, NUL-terminated; caller frees (heap_caps_free) */
    size_t len;
    char   code[ADDON_UPDATE_CODE_LEN];    /**< snake_case failure code, ""       */
} adu_fetch_result_t;

/** GET @p url (https only) into PSRAM, at most ADU_LIST_MAX_BYTES, with the
 *  ETag when one is known; two attempts for a transport failure or a 5xx. */
esp_err_t adu_fetch_list(const char *url, const char *cert_set,
                         const char *etag, adu_fetch_result_t *out);

/** The code a failed request comes down to: a refused certificate named
 *  (`cert_expired`, ...), else `fetch_failed`. */
const char *adu_transport_code(esp_err_t err, const http_client_stream_info_t *info);

/* ---- the package download (addon_update_download.c) ------------------------------ */

typedef struct
{
    char     code[ADDON_UPDATE_CODE_LEN];   /**< "" fine, else the failure           */
    char     detail[ADDON_UPDATE_DETAIL_LEN];
    uint32_t received;
    uint8_t  digest[32];                    /**< SHA-256 of what was received         */
} adu_dl_result_t;

/**
 * GET the package at @p url (https only) into @p buf, exactly @p size bytes:
 * Content-Length must be @p size and one byte more stops the stream; the
 * SHA-256 is computed as it arrives. Three attempts for a transport failure
 * or a 5xx (adu_fetch_retryable), 3 s apart. Progress and the attempt go to
 * the job (under the lock), the sleep hold is renewed, and ADU->abort or
 * ADU->stopped ends it with the code `aborted`. Returns ESP_OK when
 * @p out->code is "".
 */
esp_err_t adu_download(const char *url, const char *cert_set, uint8_t *buf,
                       uint32_t size, adu_dl_result_t *out);

/* ---- the engine's state (addon_update.c) -------------------------------------- */

typedef enum
{
    ADU_CMD_CHECK = 0,
    ADU_CMD_INSTALL,        /**< the job is in ADU->job (set by the request)    */
} adu_cmd_type_t;

typedef struct
{
    uint8_t  type;
    uint32_t job_id;
} adu_cmd_t;

typedef struct
{
    bool     checked;
    int64_t  time;          /**< unix seconds, 0 without a clock                  */
    int64_t  mono_us;
    bool     ok;
    bool     etag_hit;
    char     error[ADDON_UPDATE_CODE_LEN];
    uint32_t count;
} adu_check_t;

typedef struct
{
    bool     active;
    uint32_t id;
    addon_update_job_state_t state;
    char     addon[ADDON_ID_LEN];
    char     version[ADDON_VERSION_LEN];
    uint32_t received;
    uint32_t total;
    uint8_t  attempt;
    char     error[ADDON_UPDATE_CODE_LEN];
    char     detail[ADDON_UPDATE_DETAIL_LEN];
    bool     restart_needed;
    /* an install job (set when the request is accepted, 2026-12-30) */
    bool     install;       /**< an install, not a check                        */
    char     from[ADDON_VERSION_LEN];
    uint32_t flags;         /**< ADDON_UPDATE_FLAG_*                             */
    char     confirm[ADU_CONFIRM_LEN];   /**< the permissions the user confirmed  */
} adu_job_t;

/** One PSRAM object (about 45 KB, the list most of it), read and written
 *  under adu_lock() by every file of the component. */
typedef struct
{
    adu_list_t       list;
    bool             list_valid;
    adu_list_state_t list_state;
    uint16_t         list_dropped;
    char             list_url[ADDON_UPDATE_URL_LEN];
    char             list_base[ADU_BASE_URL_LEN];   /**< the base the list came from */
    char             etag[64];
    adu_check_t      check;
    adu_job_t        job;
    uint32_t         job_seq;
    uint32_t         check_queued;   /**< 2026-12-30: check waiting in the queue, 0 = none */
    addon_update_result_t results[ADDON_MAX];   /**< last install per add-on, RAM */
    bool             inited;
    bool             started;
    volatile bool    stopped;
    volatile bool    abort;
    int64_t          net_up_us;
    int64_t          next_check_us;
    int64_t          hold_us;
    addon_update_event_cb_t   event_cb;
    addon_update_source_fn    source;
    addon_update_uplink_fn    uplink;
    addon_update_busy_fn      busy;
    QueueHandle_t    cmds;
} adu_state_t;

adu_state_t *adu_state(void);
#define ADU (adu_state())

void adu_lock(void);
void adu_unlock(void);

/** The source as it is now: the settings and the provider, resolved. */
void adu_source_now(adu_source_t *out);

bool adu_network_up(void);
const char *adu_uplink(bool *is_cellular);
bool adu_firmware_busy(void);
/** The check interval with its +-10 % jitter, in microseconds. */
int64_t adu_jittered_interval_us(void);
void adu_notify(void);                                    /* NOT under the lock */
void adu_renew_hold(void);

/* ---- the check runner (addon_update_check.c), on the task ------------------------ */

void adu_run_check(uint32_t job_id);

/** Read the list again and fold it into the view (the check's work without
 *  its job): the source, the fetch with the ETag, the parse, the counters
 *  and the schedule. @p o gets how it ended. Not under the lock. */
void adu_refresh_list(adu_outcome_t *o);

/* ---- the install job (addon_update_job.c), on the task -------------------------- */

void adu_run_install(const adu_cmd_t *cmd);
/** A command taken while the service is stopping: an install's job ends
 *  `aborted` (nothing else would end it). */
void adu_drop_cmd(const adu_cmd_t *cmd);
/** Remember how an install ended (under the lock). */
void adu_result_put(const char *id, const char *from, const char *to,
                    addon_update_job_state_t state, const char *error,
                    const char *detail);
const addon_update_result_t *adu_result_get(const char *id);   /* under the lock */

/* ---- the status builder (addon_update_status.c) --------------------------------------- */

esp_err_t adu_status_build(addon_update_status_t *out);
const char *adu_job_state_str(addon_update_job_state_t s);

/* ---- routes and the console ------------------------------------------------------------- */

esp_err_t adu_register_http(void);

#ifdef __cplusplus
}
#endif
