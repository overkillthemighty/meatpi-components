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
 * @file addon_update_core.h
 * @brief The PURE half of addon_update (2026-12-30), host-tested: the
 *        version grammar and order, channel visibility, the bounded
 *        parse of the add-on release list (schema 1), the selection of the
 *        release an installed add-on is offered, the address of the list,
 *        the source (the firmware updater's or an own one) and the HA
 *        summary text. No IDF dependencies (cJSON and addon_manager's
 *        pure permission API only).
 *
 * The list is `<base_url><device_type>/addons/manifest.json`. The
 * version grammar and the channel rules are fw_update's, copied here so
 * that this component stands on its own.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "addon_manager.h"

#ifdef __cplusplus
extern "C" {
#endif

/* ---- versions and channels ------------------------------------------------ */

#define ADU_PRE_NONE 0U
#define ADU_PRE_ALFA 1U
#define ADU_PRE_BETA 2U

typedef struct
{
    uint16_t major;
    uint16_t minor;
    uint16_t patch;
    uint8_t  pre;    /**< ADU_PRE_*                                    */
    uint16_t pre_n;  /**< the N of alfa.N / beta.N                     */
} adu_version_t;

/** The strict grammar: MAJOR.MINOR.PATCH[-(alfa|beta).N], no leading zeros,
 *  every number below 65536. */
bool adu_version_parse(const char *s, adu_version_t *out);

/** The order: numbers first; a release beats a prerelease; beta beats alfa;
 *  N numerically. */
int adu_version_cmp(const adu_version_t *a, const adu_version_t *b);

#define ADU_CH_STABLE 0U
#define ADU_CH_BETA   1U
#define ADU_CH_ALFA   2U

/** -1 for anything but stable / beta / alfa. */
int adu_channel_from_str(const char *s);
const char *adu_channel_str(uint8_t ch);

/** visible(stable) = {stable}; visible(beta) = {stable, beta};
 *  visible(alfa) = all three. */
bool adu_channel_visible(uint8_t device_channel, uint8_t release_channel);

/* ---- the list ---------------------------------------------------------------- */

#define ADU_LIST_MAX_BYTES   (48U * 1024U)   /**< the body, else too_large      */
#define ADU_MAX_ADDONS       32U
#define ADU_MAX_PER_ADDON    8U
#define ADU_POOL_MAX         64U             /**< releases kept in all           */
#define ADU_MAX_PERMS        12U

#define ADU_ID_LEN        ADDON_ID_LEN       /* 16 */
#define ADU_VER_LEN       ADDON_VERSION_LEN  /* 16 */
#define ADU_NAME_LEN      32U
#define ADU_SUMMARY_LEN   100U
#define ADU_HOMEPAGE_LEN  128U
#define ADU_NOTES_LEN     80U
#define ADU_MINFW_LEN     24U
#define ADU_URL_LEN       144U
#define ADU_SHA_LEN       65U
#define ADU_DATE_LEN      11U
#define ADU_REASON_LEN    48U
#define ADU_CPU_LEN       8U

typedef struct
{
    adu_version_t ver;
    char     version[ADU_VER_LEN];
    uint8_t  channel;                 /**< ADU_CH_*                            */
    bool     yanked;
    char     yank_reason[ADU_REASON_LEN];
    char     date[ADU_DATE_LEN];      /**< "YYYY-MM-DD" or ""                  */
    char     summary[ADU_SUMMARY_LEN];
    char     notes[ADU_NOTES_LEN];    /**< relative to base_url, or https      */
    char     min_fw[ADU_MINFW_LEN];   /**< "X.Y.Z[-pre.N]" or "" (none)        */
    char     url[ADU_URL_LEN];        /**< the package, https                  */
    uint32_t size;                    /**< 1..addon_manager_package_max()      */
    char     sha256[ADU_SHA_LEN];     /**< lowercase hex                       */
    addon_perms_t perms;              /**< validated by addon_manager          */
    uint16_t psram_kb;
    uint32_t sd_kb;
    char     cpu[ADU_CPU_LEN];        /**< "low" | "normal" | ""               */
} adu_release_t;

typedef struct
{
    char    id[ADU_ID_LEN];
    char    name[ADU_NAME_LEN];
    char    summary[ADU_SUMMARY_LEN];
    char    homepage[ADU_HOMEPAGE_LEN];   /**< https or ""                      */
    uint8_t first;                        /**< index of its newest release      */
    uint8_t n;                            /**< its releases, newest first       */
} adu_addon_t;

typedef struct
{
    char     device_type[32];
    char     updated[24];
    uint8_t  n_addons;
    uint8_t  n_rel;
    uint16_t dropped;          /**< releases left out: malformed or over a bound */
    uint16_t skipped_addons;   /**< add-ons left out: bad or repeated id, over 32 */
    adu_addon_t   addon[ADU_MAX_ADDONS];
    adu_release_t rel[ADU_POOL_MAX];
} adu_list_t;

typedef enum
{
    ADU_PARSE_OK = 0,
    ADU_PARSE_INVALID,       /**< not the document (schema, kind, shape)     */
    ADU_PARSE_WRONG_DEVICE,  /**< another device type's list                 */
    ADU_PARSE_TOO_LARGE,     /**< over 48 KB                                 */
} adu_parse_rc_t;

/** The snake_case code of a parse result: "" for OK, else list_invalid,
 *  list_wrong_device or too_large. */
const char *adu_parse_code(adu_parse_rc_t rc);

/**
 * Parse a release list. A release with a malformed field is dropped and
 * counted (`dropped`): the version or min_fw outside the grammar, a channel
 * that is not stable/beta/alfa, a package address that is not https, a size
 * outside 1..addon_manager_package_max(), a sha256 that is not 64 lowercase
 * hex digits, more than 12 permission names or one addon_manager does not
 * know (the release then cannot be installed: it fails closed). An add-on
 * with a bad id, or an id already seen (the first wins), is skipped.
 * Beyond 32 add-ons, 8 releases for each and 64 in all, the rest is left out
 * (`dropped`). Unknown keys are ignored. Each add-on's releases end up newest
 * first. @p out is cleared first.
 * @param err   a short reason for the log (nullable)
 */
adu_parse_rc_t adu_list_parse(const char *json, size_t len,
                              const char *device_type, adu_list_t *out,
                              char *err, size_t err_len);

/** One release of an add-on by index (0 = newest); NULL past the end. */
const adu_release_t *adu_list_release(const adu_list_t *l, const adu_addon_t *a,
                                      size_t i);

/** The add-on named @p id, NULL when the list has none. */
const adu_addon_t *adu_list_find(const adu_list_t *l, const char *id);

/* ---- the selection ------------------------------------------------------------- */

/** Whether the running firmware meets a release's min_fw: addon_manager_
 *  firmware_ok() on the device. */
typedef bool (*adu_fw_ok_fn)(const char *min_fw, const char *running);

typedef struct
{
    bool listed;            /**< the list has this add-on                       */
    bool known;             /**< its installed version is one of the releases   */
    bool installed_yanked;
    char yank_reason[ADU_REASON_LEN];
    bool available;         /**< a release to offer                             */
    const adu_release_t *offer;    /**< the release to install, NULL none       */
    const adu_release_t *blocked;  /**< the newest newer one the firmware is too old for */
    char reason[24];        /**< "" | up_to_date | unknown_version |
                                 needs_firmware | not_listed                  */
    char needs_fw[ADU_MINFW_LEN];  /**< with needs_firmware                     */
} adu_selection_t;

/**
 * What an installed add-on is offered (spec section 3). Only a release
 * that is visible on @p channel and not yanked is a candidate; one that
 * is newer than @p installed and whose min_fw @p fw_ok accepts is offered
 * (the newest). A channel never offers a downgrade. An @p installed that
 * does not parse as a version is offered the newest candidate (reason
 * unknown_version). Newer candidates that all need a newer firmware: not
 * available, needs_firmware with the newest one's min_fw in needs_fw.
 * @param running  the running firmware's version string
 */
void adu_select(const adu_list_t *l, const char *id, const char *installed,
                uint8_t channel, const char *running, adu_fw_ok_fn fw_ok,
                adu_selection_t *out);

/** Both are lists of permission names separated by commas, no spaces: the
 *  same set in any order (a name twice counts once). */
bool adu_names_same_set(const char *a, const char *b);

/* ---- the source and the list's address ------------------------------------------- */

#define ADU_BASE_URL_LEN 129
#define ADU_CERT_LEN     25

#define ADU_FROM_DEFAULT  0U   /**< stable: nothing said anywhere          */
#define ADU_FROM_FIRMWARE 1U   /**< the firmware updater's channel          */
#define ADU_FROM_OWN      2U   /**< this component's `channel` setting      */

typedef struct
{
    bool     have;                         /**< an address to ask             */
    char     base_url[ADU_BASE_URL_LEN];
    bool     base_is_http;                 /**< plain http: kept, never used   */
    char     cert_set[ADU_CERT_LEN];
    uint8_t  channel;                      /**< ADU_CH_*                       */
    uint8_t  channel_from;                 /**< ADU_FROM_*                     */
} adu_source_t;

/** What the firmware updater applies (the provider main wires). */
typedef struct
{
    char base_url[ADU_BASE_URL_LEN];
    char cert_set[ADU_CERT_LEN];
    char channel[8];
} adu_fw_source_t;

/**
 * The source: an own base_url (with its own cert_set) wins, else the
 * firmware updater's (@p fw, NULL when no provider). The channel: an own one
 * (@p own_channel 0..2, -1 inherit), else the firmware updater's, else stable.
 * @p own_base and @p own_cert may be empty or NULL.
 */
void adu_source_resolve(const char *own_base, const char *own_cert,
                        int own_channel, const adu_fw_source_t *fw,
                        adu_source_t *out);

/** A base_url: http(s)://host..., printable ASCII, ends with '/'. @p is_http
 *  (nullable) says whether it is plain http. */
bool adu_base_url_valid(const char *base_url, bool *is_http);

/** Whether @p url may be fetched: it starts with `https://` and names a host. */
bool adu_url_is_https(const char *url);

/** `<base_url><device_type>/addons/manifest.json`. False when it does not fit
 *  or an argument is empty. */
bool adu_list_url(const char *base_url, const char *device_type, char *out,
                  size_t cap);

/** A release's notes address: an https one as it is, else relative to
 *  @p base_url. "" when there is none. */
void adu_notes_url(const char *base_url, const char *notes, char *out,
                   size_t cap);

/* ---- how a check ended --------------------------------------------------------------- */

typedef enum
{
    ADU_LIST_NEVER = 0,
    ADU_LIST_OK,
    ADU_LIST_NO_LIST,     /**< 404: the repository has no add-on list           */
    ADU_LIST_ERROR,
    ADU_LIST_NOT_HTTPS,
} adu_list_state_t;

const char *adu_list_state_str(adu_list_state_t s);

typedef struct
{
    bool             ok;           /**< the check counts as done (a 404 too)   */
    adu_list_state_t state;
    char             error[24];    /**< "" when ok                              */
} adu_outcome_t;

/** The outcome of a fetch that ended with @p code ("" success, "not_found" the
 *  list does not exist: a calm no_list with ok:true, "not_https", else an
 *  error code that is kept as it is). */
void adu_outcome_from_fetch(const char *code, adu_outcome_t *out);

/* ---- the HA summary -------------------------------------------------------------------- */

/**
 * "meshtastic 0.1.5, ridgid 0.1.1" for @p n add-ons into @p out (@p cap
 * bytes including the NUL). When they do not all fit the list is cut at an
 * add-on and ends with ", +N" for the N left out (just "+N" when not even
 * the first fits).
 */
void adu_ha_names(const char *const *ids, const char *const *versions, size_t n,
                  char *out, size_t cap);

/* ---- the install: what to do with a request (addon_update_install_core.c) ----------- */

/** The packages' staging buffer needs this much PSRAM left beyond its own size
 *  (2026-12-30): the largest free block must be at least size + this. */
#define ADU_PSRAM_MARGIN        (256U * 1024U)
/** The TLS handshake of the package download (internal RAM): free >= 24 KB
 *  and the largest block >= 8 KB. */
#define ADU_TLS_INTERNAL_FREE   (24U * 1024U)
#define ADU_TLS_INTERNAL_BLOCK  (8U * 1024U)
#define ADU_CONFIRM_LEN         400U   /**< a confirm list: 12 names of 31, commas */
#define ADU_ADDED_LEN           160U   /**< the permissions an update adds         */

typedef struct
{
    bool ok;                    /**< a release to install, or already installed   */
    bool already;               /**< the named version is the installed one       */
    int  http;                  /**< 200, 404 or 409                              */
    char code[32];              /**< the refusal's snake_case code, "" when ok    */
    const adu_release_t *rel;   /**< the release to install (NULL when already)   */
    char needs_fw[ADU_MINFW_LEN];  /**< with needs_firmware                       */
} adu_plan_t;

/**
 * What an install request is about (spec sections 5 and 6, 2026-12-30). Only
 * an INSTALLED add-on can be updated (no catalog): @p installed is its
 * version (the one waiting for a restart, if any), NULL when it is not
 * installed, which is `unknown_addon` (404) as an add-on the list does not
 * have is. A @p version (NULL or "" = the offered release) that is the
 * installed one is `already`, whatever the list says. Else, in this order:
 * `unknown_version` (404: the list has no such release), `not_visible` (404:
 * not on @p channel), `yanked` (404), `downgrade` (409: older than the
 * installed one without @p allow_downgrade), `needs_firmware` (409, with
 * needs_fw). No version: the offered release of adu_select(); nothing newer
 * is `up_to_date` (409), a newer one the firmware is too old for
 * `needs_firmware`.
 */
void adu_install_resolve(const adu_list_t *l, const char *id, const char *version,
                         const char *installed, uint8_t channel, const char *running,
                         adu_fw_ok_fn fw_ok, bool allow_downgrade, adu_plan_t *out);

/**
 * The permission confirm: the permissions @p release has that @p installed
 * does not cover (addon_manager_perms_added()) go into @p added (comma
 * separated). True when there are none, or when @p confirm_csv names exactly
 * them as a set (any order, a name twice counts once). False: the install
 * needs `needs_confirm_permissions` with @p added. @p confirm_csv NULL = none.
 */
bool adu_confirm_check(const addon_perms_t *installed, const addon_perms_t *release,
                       const char *confirm_csv, char *added, size_t added_cap);

/** The staging buffer: the largest free PSRAM block is at least size + 256 KB. */
bool adu_psram_ok(size_t largest_free, uint32_t size);
/** The TLS pre-flight: internal RAM free >= 24 KB and its largest block >= 8 KB. */
bool adu_tls_ram_ok(size_t internal_free, size_t internal_largest);
/** The server's Content-Length is exactly the listed size (unknown, -1, is not). */
bool adu_length_ok(int64_t content_length, uint32_t size);

/** 64 lowercase hex digits and a NUL for a SHA-256 digest. */
void adu_digest_hex(const uint8_t digest[32], char out[65]);

/** What the download holds against the list: "" fine, `size_mismatch` when
 *  @p received is not @p size, `sha256_mismatch` when the digest is not
 *  @p want_hex. */
const char *adu_verify(uint32_t received, uint32_t size, const uint8_t digest[32],
                       const char *want_hex);

/** Whether a failed download is asked again: a transport failure
 *  (`fetch_failed`) or a 5xx answer (`http_5xx`); a refused certificate, a
 *  4xx, a wrong length or an abort is final. */
bool adu_fetch_retryable(const char *code);

/** `package_mismatch` when addon_manager refused the package for not being
 *  the release the list describes (its id and version, or its permissions),
 *  else `install_refused`. */
const char *adu_install_refusal_code(const char *sentence);

/* ---- the job's decisions, pure (2026-12-30, review of the install job) ------------ */

/** What a check request does when a job may be running: start one, join the
 *  running check, or answer busy (an install is running, even in its own
 *  `checking` step: the job is not a check's to share). */
typedef enum
{
    ADU_CHECK_START = 0,
    ADU_CHECK_JOIN,
    ADU_CHECK_BUSY,
    ADU_CHECK_JOIN_QUEUED,  /**< 2026-12-30: no job yet; a check waits in the queue */
} adu_check_request_t;

/** @p check_queued: a check command is in the queue and has not been taken
 *  (its job is made when the task takes it): a new request joins it, so the
 *  4-slot queue never fills with checks that an install then cannot enter. */
adu_check_request_t adu_check_request(bool job_active, bool job_install,
                                      bool job_checking, bool check_queued);

/** What an install job does right before it starts writing (2026-12-30). */
typedef enum
{
    ADU_START_GO = 0,
    ADU_START_STOP,         /**< the sleep stop or an abort: ends `aborted`      */
    ADU_START_RESTARTING,   /**< a restart was decided: ends `aborted`, with
                                 ADU_RESTARTING_DETAIL                        */
    ADU_START_FIRMWARE,     /**< a firmware job began: fails `busy_firmware`    */
} adu_start_t;

#define ADU_RESTARTING_DETAIL \
    "the WiCAN is restarting: try again after it is back"

adu_start_t adu_install_start_decision(bool stop_wanted, bool restarting,
                                       bool firmware_busy);

/** A command taken from the queue while the service is stopping (the sleep):
 *  true when it must end the job it belongs to (`aborted`), because the job
 *  was made when the install was accepted and nobody else will end it. A
 *  check has no job yet; a command of an older or another job ends nothing. */
bool adu_stopped_cmd_ends_job(bool cmd_is_install, uint32_t cmd_job_id,
                              bool job_active, bool job_install, uint32_t job_id);

/** The code of an install job that could not go on after resolving again:
 *  `unknown_addon` when the add-on is no longer installed, else the plan's
 *  code when the plan refused, else `up_to_date`. */
const char *adu_resolve_failure_code(bool installed, bool plan_ok,
                                     const char *plan_code);

/** What the download does after an attempt ended with @p code ("" fine). */
typedef enum
{
    ADU_ATTEMPT_DONE = 0,     /**< no more attempts: the code stands              */
    ADU_ATTEMPT_RETRY,        /**< another attempt after the pause                */
    ADU_ATTEMPT_ABORT,        /**< an abort or the sleep stop: end `aborted`      */
} adu_attempt_next_t;

adu_attempt_next_t adu_attempt_next(const char *code, int attempt, int attempts,
                                    bool stop_wanted);

/** The detail of a download whose Content-Length is not the listed size: the
 *  server did not send one (chunked, -1) or says another number. */
void adu_length_detail(int64_t content_length, uint32_t size, char *out, size_t cap);

/** A list read from the network: parsed into @p scratch and, only when it is
 *  accepted, copied over @p held. A refused list (`list_invalid`,
 *  `list_wrong_device`, ...) leaves the last good one as it was. Returns the
 *  parse's verdict; @p why as adu_list_parse(). */
adu_parse_rc_t adu_list_replace(adu_list_t *held, adu_list_t *scratch,
                                const char *json, size_t len,
                                const char *device_type, char *why, size_t cap);

/** The HTTP status of a refusal code: 404 for unknown_addon, unknown_version,
 *  not_visible and yanked; 400 bad_request; else 409. */
int adu_code_status(const char *code);

/** The plain sentence of a code (the route's `error`); the code itself when
 *  it has none. */
const char *adu_code_text(const char *code);

/* the request body's fields, for the 400 sentences */
typedef enum
{
    ADU_ARG_BODY = 0,
    ADU_ARG_ID,
    ADU_ARG_VERSION,
    ADU_ARG_CONFIRM,
    ADU_ARG_RESTART,
    ADU_ARG_DOWNGRADE,
} adu_arg_t;

#define ADU_CONFIRM_MAX_NAMES 12U

/** The 400 sentence for a bad field: it names the field and the allowed range. */
const char *adu_arg_text(adu_arg_t which);

/** An add-on id: 1 to 15 characters of a-z, 0-9 and _ (addon_manager's rule). */
bool adu_id_valid(const char *id);

/** One name of `confirm_permissions`: 1 to 31 printable characters, no comma
 *  or space (the names addon_manager reads are of that shape). */
bool adu_confirm_name_ok(const char *name);

#ifdef __cplusplus
}
#endif
