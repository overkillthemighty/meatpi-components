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
 * @file addon_update_install_core.c
 * @brief PURE (2026-12-30, host-tested): what an install request is about
 *        (the release, `already`, or a refusal with its code), the
 *        permission confirm, the memory rules of the download, the digest
 *        check, which failures are asked again, how addon_manager's refusal
 *        is named, and the sentences of the codes. The job on the task
 *        (addon_update_job.c) and the route (addon_update_http.c) only
 *        apply these.
 */
#include "addon_update_core.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

/* ---- the request ------------------------------------------------------------- */

static void refuse(adu_plan_t *p, int http, const char *code)
{
    p->ok = false;
    p->http = http;
    snprintf(p->code, sizeof(p->code), "%s", code);
}

static const adu_release_t *find_version(const adu_list_t *l, const adu_addon_t *a,
                                         const char *version)
{
    for (size_t i = 0; i < a->n; i++)
    {
        const adu_release_t *r = adu_list_release(l, a, i);

        if (strcmp(r->version, version) == 0)
        {
            return r;
        }
    }

    return NULL;
}

/** The offered release, or the refusal when there is none. */
static void resolve_offer(const adu_list_t *l, const char *id, const char *installed,
                          uint8_t channel, const char *running, adu_fw_ok_fn fw_ok,
                          adu_plan_t *out)
{
    adu_selection_t sel;

    adu_select(l, id, installed, channel, running, fw_ok, &sel);

    if (sel.offer != NULL)
    {
        out->ok = true;
        out->http = 200;
        out->rel = sel.offer;
        return;
    }

    if (sel.blocked != NULL)
    {
        refuse(out, 409, "needs_firmware");
        snprintf(out->needs_fw, sizeof(out->needs_fw), "%s", sel.needs_fw);
        return;
    }

    /* nothing newer on this channel (an installed version that does not read
       as a version and nothing at all to offer comes to the same) */
    refuse(out, 409, "up_to_date");
}

void adu_install_resolve(const adu_list_t *l, const char *id, const char *version,
                         const char *installed, uint8_t channel, const char *running,
                         adu_fw_ok_fn fw_ok, bool allow_downgrade, adu_plan_t *out)
{
    bool named = version != NULL && version[0] != '\0';
    const adu_addon_t *a;
    const adu_release_t *r;
    adu_version_t have;
    bool have_ok;

    memset(out, 0, sizeof(*out));

    if (installed == NULL || id == NULL)
    {
        refuse(out, 404, "unknown_addon");
        return;
    }

    if (named && strcmp(version, installed) == 0)
    {
        out->ok = true;
        out->already = true;
        out->http = 200;
        return;
    }

    a = (l != NULL) ? adu_list_find(l, id) : NULL;

    if (a == NULL)
    {
        refuse(out, 404, "unknown_addon");
        return;
    }

    if (!named)
    {
        resolve_offer(l, id, installed, channel, running, fw_ok, out);
        return;
    }

    r = find_version(l, a, version);

    if (r == NULL)
    {
        refuse(out, 404, "unknown_version");
        return;
    }

    if (!adu_channel_visible(channel, r->channel))
    {
        refuse(out, 404, "not_visible");
        return;
    }

    if (r->yanked)
    {
        refuse(out, 404, "yanked");
        return;
    }

    have_ok = adu_version_parse(installed, &have);

    if (have_ok && adu_version_cmp(&r->ver, &have) < 0 && !allow_downgrade)
    {
        refuse(out, 409, "downgrade");
        return;
    }

    if (fw_ok != NULL && !fw_ok(r->min_fw, running))
    {
        refuse(out, 409, "needs_firmware");
        snprintf(out->needs_fw, sizeof(out->needs_fw), "%s", r->min_fw);
        return;
    }

    out->ok = true;
    out->http = 200;
    out->rel = r;
}

bool adu_confirm_check(const addon_perms_t *installed, const addon_perms_t *release,
                       const char *confirm_csv, char *added, size_t added_cap)
{
    size_t n = addon_manager_perms_added(installed, release, added, added_cap);

    if (n == 0)
    {
        if (added != NULL && added_cap > 0)
        {
            added[0] = '\0';
        }

        return true;
    }

    return confirm_csv != NULL && added != NULL &&
           adu_names_same_set(confirm_csv, added);
}

/* ---- the download ---------------------------------------------------------------- */

bool adu_psram_ok(size_t largest_free, uint32_t size)
{
    return largest_free >= (size_t)size + ADU_PSRAM_MARGIN;
}

bool adu_tls_ram_ok(size_t internal_free, size_t internal_largest)
{
    return internal_free >= ADU_TLS_INTERNAL_FREE &&
           internal_largest >= ADU_TLS_INTERNAL_BLOCK;
}

bool adu_length_ok(int64_t content_length, uint32_t size)
{
    return content_length >= 0 && content_length == (int64_t)size;
}

void adu_digest_hex(const uint8_t digest[32], char out[65])
{
    static const char HEX[] = "0123456789abcdef";

    for (size_t i = 0; i < 32; i++)
    {
        out[2 * i] = HEX[digest[i] >> 4];
        out[2 * i + 1] = HEX[digest[i] & 0x0FU];
    }

    out[64] = '\0';
}

const char *adu_verify(uint32_t received, uint32_t size, const uint8_t digest[32],
                       const char *want_hex)
{
    char have[65];

    if (received != size)
    {
        return "size_mismatch";
    }

    adu_digest_hex(digest, have);
    return (want_hex != NULL && strcmp(have, want_hex) == 0) ? "" : "sha256_mismatch";
}

bool adu_fetch_retryable(const char *code)
{
    if (code == NULL)
    {
        return false;
    }

    return strcmp(code, "fetch_failed") == 0 ||
           (strncmp(code, "http_5", 6) == 0 && isdigit((unsigned char)code[6]) &&
            isdigit((unsigned char)code[7]) && code[8] == '\0');
}

const char *adu_install_refusal_code(const char *sentence)
{
    if (sentence != NULL &&
        strncmp(sentence, "the add-on changed while the update", 35) == 0)
    {
        return "changed";       /* addon_manager's 409: another version is there now */
    }

    if (sentence != NULL &&
        ((strncmp(sentence, "the package is ", 15) == 0 &&
          strstr(sentence, ", the release list says ") != NULL) ||
         strncmp(sentence, "the package asks for other permissions", 38) == 0))
    {
        return "package_mismatch";
    }

    return "install_refused";
}

/* ---- the job's decisions --------------------------------------------------------- */

adu_check_request_t adu_check_request(bool job_active, bool job_install,
                                      bool job_checking, bool check_queued)
{
    if (!job_active)
    {
        return check_queued ? ADU_CHECK_JOIN_QUEUED : ADU_CHECK_START;
    }

    return (job_checking && !job_install) ? ADU_CHECK_JOIN : ADU_CHECK_BUSY;
}

adu_start_t adu_install_start_decision(bool stop_wanted, bool restarting,
                                       bool firmware_busy)
{
    if (stop_wanted)
    {
        return ADU_START_STOP;
    }

    if (restarting)
    {
        return ADU_START_RESTARTING;
    }

    return firmware_busy ? ADU_START_FIRMWARE : ADU_START_GO;
}

bool adu_stopped_cmd_ends_job(bool cmd_is_install, uint32_t cmd_job_id,
                              bool job_active, bool job_install, uint32_t job_id)
{
    return cmd_is_install && job_active && job_install && cmd_job_id == job_id;
}

const char *adu_resolve_failure_code(bool installed, bool plan_ok,
                                     const char *plan_code)
{
    if (!installed)
    {
        return "unknown_addon";
    }

    return (!plan_ok && plan_code != NULL && plan_code[0] != '\0') ? plan_code
                                                                   : "up_to_date";
}

adu_attempt_next_t adu_attempt_next(const char *code, int attempt, int attempts,
                                    bool stop_wanted)
{
    if (!adu_fetch_retryable(code) || attempt >= attempts)
    {
        return ADU_ATTEMPT_DONE;
    }

    return stop_wanted ? ADU_ATTEMPT_ABORT : ADU_ATTEMPT_RETRY;
}

void adu_length_detail(int64_t content_length, uint32_t size, char *out, size_t cap)
{
    if (content_length < 0)
    {
        snprintf(out, cap, "the server did not send the size of the package, "
                 "the release list says %lu bytes", (unsigned long)size);
        return;
    }

    snprintf(out, cap, "the server says %lld bytes, the release list says %lu",
             (long long)content_length, (unsigned long)size);
}

adu_parse_rc_t adu_list_replace(adu_list_t *held, adu_list_t *scratch,
                                const char *json, size_t len,
                                const char *device_type, char *why, size_t cap)
{
    adu_parse_rc_t rc = adu_list_parse(json, len, device_type, scratch, why, cap);

    if (rc == ADU_PARSE_OK)
    {
        *held = *scratch;
    }

    return rc;
}

/* ---- words ------------------------------------------------------------------------- */

int adu_code_status(const char *code)
{
    static const char *const NOT_FOUND[] =
    {
        "unknown_addon", "unknown_version", "not_visible", "yanked",
    };

    if (code == NULL)
    {
        return 409;
    }

    if (strcmp(code, "bad_request") == 0)
    {
        return 400;
    }

    for (size_t i = 0; i < sizeof(NOT_FOUND) / sizeof(NOT_FOUND[0]); i++)
    {
        if (strcmp(code, NOT_FOUND[i]) == 0)
        {
            return 404;
        }
    }

    return 409;
}

const char *adu_code_text(const char *code)
{
    static const struct
    {
        const char *code;
        const char *text;
    } TEXTS[] =
    {
        { "busy", "another add-on update job is running" },
        { "busy_firmware", "a firmware update or upload is running: add-on updates wait" },
        { "no_network", "the device is not connected to a network" },
        { "no_source", "there is no address to read the add-on list from yet" },
        { "not_https", "the add-on list address is plain http: updates go over https only" },
        { "no_list", "the release repository has no add-on list" },
        { "no_manifest", "the add-on release list has not been read yet: check for updates first" },
        { "unknown_addon",
          "that add-on is not installed here, or the release list does not have it" },
        { "unknown_version", "the release list has no such version of this add-on" },
        { "not_visible", "that release is not on this device's update channel" },
        { "yanked", "that release was withdrawn and cannot be installed" },
        { "up_to_date", "this add-on is already up to date" },
        { "needs_firmware", "that release needs a newer firmware than this device runs" },
        { "needs_confirm_permissions",
          "that release asks for more permissions: confirm them to install it" },
        { "downgrade", "that is an older version: it installs only with allow_downgrade" },
        { "cellular_blocked", "add-on downloads wait for WiFi: the device is on mobile data" },
        { "insufficient_ram", "not enough free memory for a secure download right now" },
        { "no_memory", "not enough free external memory to hold the package right now" },
        { "changed",
          "the add-on was changed by something else while the update was fetched: "
          "nothing was overwritten" },
        { "no_job", "no add-on install is running" },
        { "too_late", "the package is being installed and can no longer be stopped" },
        { "bad_request", "bad request" },
    };

    if (code == NULL)
    {
        return "";
    }

    for (size_t i = 0; i < sizeof(TEXTS) / sizeof(TEXTS[0]); i++)
    {
        if (strcmp(TEXTS[i].code, code) == 0)
        {
            return TEXTS[i].text;
        }
    }

    return code;
}

const char *adu_arg_text(adu_arg_t which)
{
    switch (which)
    {
        case ADU_ARG_ID:
            return "`id` must be 1 to 15 characters of a-z, 0-9 and _";
        case ADU_ARG_VERSION:
            return "`version` must be like 0.1.5, 0.1.5-beta.2 or 0.1.5-alfa.3";
        case ADU_ARG_CONFIRM:
            return "`confirm_permissions` must be a list of at most 12 permission "
                   "names of 1 to 31 characters";
        case ADU_ARG_RESTART:
            return "`restart` must be true or false";
        case ADU_ARG_DOWNGRADE:
            return "`allow_downgrade` must be true or false";
        default:
            return "the body must be a JSON object";
    }
}

bool adu_confirm_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n < 1U || n > 31U)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        unsigned char c = (unsigned char)name[i];

        if (c <= 0x20U || c >= 0x7FU || c == ',')
        {
            return false;
        }
    }

    return true;
}
