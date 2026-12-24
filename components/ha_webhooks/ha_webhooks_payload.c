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
 * @file ha_webhooks_payload.c
 * @brief The push body: {schema, status, autopid_data, config, gps}
 *        (device-contract v2) built for the poster task, whole or as the
 *        keys that changed since the previous build (`changed` mode, the
 *        prev caches live here). status.device_id/fw_version/hw_version
 *        are guaranteed in EVERY push. Split out of ha_webhooks_post.c
 *        (the 700-line rule) on 2026-10-11, when `sta_ip` joined the
 *        status section (issue #977).
 *
 * Built from RAM only, so the poster's PSRAM stack is safe here:
 *   - status        -> dev_status_manager / wifi_manager / vpn_manager /
 *                      battery_monitor / mdns_manager getters (RAM)
 *   - autopid_data  -> autopid_snapshot()          (RAM cache)
 *   - config        -> autopid_config_json_dup()    (PSRAM cache, no flash)
 *   - gps           -> usb_acm_cli_gps_get()        (RAM fix cache)
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"

#include "cJSON.h"

#include "autopid.h"
#include "battery_monitor.h"
#include "dev_status_manager.h"
#include "ha_webhooks.h" /* ha_webhooks_fw_provider_t (2026-10-18) */
#include "mdns_manager.h"
#include "obd_chip.h"
#include "sdkconfig.h"
#include "settings_manager.h" /* settings_manager_json_equal */
#include "sleep_manager.h" /* status.sleep_mode (2026-11-15) */
#include "usb_acm_cli.h" /* usb_acm_cli_gps_get: the dongle fix */
#include "vpn_manager.h"
#include "wifi_manager.h" /* wifi_manager_get_sta_ip: status.sta_ip */

#include "ha_webhooks_private.h"

/* device-contract v2: the webhook payload shape version (bump only on
 * breaking changes; HA treats a missing key as 1) */
#define HW_PAYLOAD_SCHEMA 1

/* previous snapshots for "changed" diffing (PSRAM strings) */
static char *s_prev_status EXT_RAM_BSS_ATTR;
static char *s_prev_autopid EXT_RAM_BSS_ATTR;
static char *s_prev_config EXT_RAM_BSS_ATTR;
static char *s_prev_gps EXT_RAM_BSS_ATTR;
static volatile bool s_resync; /* next build = full snapshot */
/* autopid_data as the last push that was TAKEN carried it (2026-12-16):
   the base of the nulls in a full push after a lost one. Poster task
   only; another task asks for it to be forgotten through the flag. */
static char *s_taken_autopid EXT_RAM_BSS_ATTR;
static volatile bool s_forget_taken;

void hw_payload_taken(void)
{
    free(s_taken_autopid);
    s_taken_autopid = s_prev_autopid != NULL ? strdup(s_prev_autopid) : NULL;
}

void hw_payload_forget_taken(void)
{
    s_forget_taken = true; /* acted on by the next build (poster task) */
}

void hw_payload_resync(void)
{
    s_resync = true;
}

static void drop_prev_caches(void)
{
    free(s_prev_status);
    free(s_prev_autopid);
    free(s_prev_config);
    free(s_prev_gps);
    s_prev_status = NULL;
    s_prev_autopid = NULL;
    s_prev_config = NULL;
    s_prev_gps = NULL;
}

/* ---- gps section (device-contract §5.4: HA's device_tracker) -------------- */

/** The contract's `gps` block - the SAME shape as GET /api/gps minus
 *  `valid`/`age_ms`: {latitude, longitude, accuracy (m), altitude (m),
 *  speed (m/s), heading, satellites}. HA's Location tracker reads exactly
 *  this (device_tracker.py); the fix ALSO rides autopid_data as the
 *  gps_* sensors (main's GPS sink). NULL without a LIVE fix - a cached
 *  AGNSS position is never presented as current - so the section drops
 *  out and HA keeps the last known location. Source =
 *  usb_acm_cli_gps_get(): the dongle console's fix, else the
 *  espnetlink_link HTTP-polled fix (main wires that fallback). Bench
 *  2026-09-09: before this block existed the WiCAN Pro tracker in HA
 *  never left "unavailable". */
static cJSON *build_gps(void)
{
    usb_acm_gps_t g;

    if (usb_acm_cli_gps_get(&g) != ESP_OK || !g.valid)
    {
        return NULL;
    }

    cJSON *o = cJSON_CreateObject();

    if (o == NULL)
    {
        return NULL;
    }

    cJSON_AddNumberToObject(o, "latitude", g.latitude);
    cJSON_AddNumberToObject(o, "longitude", g.longitude);
    cJSON_AddNumberToObject(o, "accuracy", g.accuracy_m);
    cJSON_AddNumberToObject(o, "altitude", g.altitude_m);
    cJSON_AddNumberToObject(o, "speed", g.speed_kmph / 3.6); /* m/s */
    cJSON_AddNumberToObject(o, "heading", g.heading_deg);
    cJSON_AddNumberToObject(o, "satellites", g.satellites);
    return o;
}

/** Add the gps block WHOLE (never a key diff: a block without both
 *  latitude and longitude means nothing to the tracker) when it differs
 *  from the previous post, or always in full mode. Takes @p gps. */
static void add_gps_section(cJSON *root, cJSON *gps, bool full)
{
    char *now = cJSON_PrintUnformatted(gps);
    bool changed = full || now == NULL || s_prev_gps == NULL ||
                   strcmp(now, s_prev_gps) != 0;

    if (changed)
    {
        cJSON_AddItemToObject(root, "gps", gps);
    }
    else
    {
        cJSON_Delete(gps);
    }

    if (now != NULL)
    {
        free(s_prev_gps);
        s_prev_gps = now; /* PSRAM heap via cJSON's default alloc */
    }
}

/* ---- diff: keys in curr that are new or changed vs prev ------------------- */

static cJSON *diff_object(const cJSON *curr, const char *prev_json,
                          bool gone_as_null)
{
    cJSON *out = cJSON_CreateObject();

    if (out == NULL)
    {
        return NULL;
    }

    cJSON *prev = prev_json != NULL ? cJSON_Parse(prev_json) : NULL;
    const cJSON *it = NULL;

    cJSON_ArrayForEach(it, curr)
    {
        const char *key = it->string;

        if (key == NULL)
        {
            continue;
        }

        bool changed = true;
        const cJSON *p = prev != NULL
                             ? cJSON_GetObjectItemCaseSensitive(prev, key)
                             : NULL;

        if (p != NULL)
        {
            /* the settings manager's walk, never cJSON_Compare(): the
               config section is the Automate config file as stored,
               a client's text, and the library's compare doubles its
               time with every level of nested objects in it
               (CVE-2026-67216, 2026-12-03). Past 12 levels a member
               counts as changed and goes out again */
            changed = !settings_manager_json_equal(it, p);
        }

        if (changed)
        {
            cJSON_AddItemToObject(out, key, cJSON_Duplicate(it, true));
        }
    }

    /* a value that went away is a change: null, so HA shows unknown
       (2026-12-16, autopid_data only: status keeps e.g. the last sta_ip) */
    if (gone_as_null)
    {
        (void)hw_diff_add_gone(out, curr, prev);
    }

    if (prev != NULL)
    {
        cJSON_Delete(prev);
    }

    return out;
}

/** Add @p curr to @p root under @p name as full (dup) or diff; update the
 *  matching prev-cache (@p prev_cache NULL = the configured `full` mode,
 *  which keeps none). Empty sections are omitted (legacy behaviour). */
static void add_section(cJSON *root, const char *name, cJSON *curr,
                        bool full, char **prev_cache, bool gone_as_null)
{
    if (curr == NULL)
    {
        return;
    }

    cJSON *section;

    if (full)
    {
        section = cJSON_Duplicate(curr, true);
    }
    else
    {
        section = diff_object(curr, prev_cache != NULL ? *prev_cache : NULL,
                              gone_as_null);
    }

    /* refresh the prev cache from the full current object, after a full
       build too: the resync's full push primes the diff, so the push after
       a registration is a real diff. Until 2026-10-11 the cache stayed
       empty through the resync and the next push went out whole once more
       (the sta_ip bench caught it). */
    if (prev_cache != NULL)
    {
        char *now = cJSON_PrintUnformatted(curr);

        if (now != NULL)
        {
            free(*prev_cache);
            *prev_cache = now; /* PSRAM heap via cJSON's default alloc */
        }
    }

    if (section != NULL && cJSON_GetArraySize(section) > 0)
    {
        cJSON_AddItemToObject(root, name, section);
    }
    else if (section != NULL)
    {
        cJSON_Delete(section); /* empty -> omit */
    }
}

/* the status keys a push always carries (contract v2): the receiver's
   identity check, the update entity, the settings revision, the sleep state */
static const char *const IDENTITY_KEYS[] =
{ "device_id", "fw_version", "hw_version", "fw_update_available",
  "webhook_rev", "sleep_state", "short_wake" };

static bool identity_key(const char *name)
{
    for (size_t i = 0; i < sizeof(IDENTITY_KEYS) / sizeof(IDENTITY_KEYS[0]);
         i++)
    {
        if (strcmp(name, IDENTITY_KEYS[i]) == 0)
        {
            return true;
        }
    }

    return false;
}

/** 2026-12-24, a reduced push: of @p section only the keys @p keys names
 *  (and, for the status, the identity keys); a section left empty goes. */
static void keep_listed(cJSON *root, const char *name, const char *keys,
                        bool identity)
{
    cJSON *section = cJSON_GetObjectItemCaseSensitive(root, name);
    cJSON *it = section != NULL ? section->child : NULL;

    while (it != NULL)
    {
        cJSON *next = it->next;

        if (it->string != NULL && !hw_list_has(keys, it->string) &&
            !(identity && identity_key(it->string)))
        {
            cJSON_DeleteItemFromObjectCaseSensitive(section, it->string);
        }

        it = next;
    }

    if (!identity && section != NULL && cJSON_GetArraySize(section) == 0)
    {
        cJSON_DeleteItemFromObjectCaseSensitive(root, name);
    }
}

/** The config section (from the PSRAM cache: no flash); @p caches as for
 *  add_section. The outcome says whether it was built. */
static hw_section_t add_config_section(cJSON *root, bool full,
                                       char **config_cache)
{
    char *cfg_json = NULL;

    esp_err_t cfg_err = autopid_config_json_dup(&cfg_json);
    cJSON *cfg = (cfg_err == ESP_OK && cfg_json != NULL)
                 ? cJSON_Parse(cfg_json) : NULL;

    /* no config at all (a device without a car profile) is not a failure;
       a config that did not parse is */
    hw_section_t outcome = hw_section_outcome(cfg_err, cfg_json != NULL);

    if (outcome == HW_SECTION_BUILT && cfg == NULL)
    {
        outcome = HW_SECTION_FAILED;
    }

    free(cfg_json);

    if (cfg != NULL)
    {
        add_section(root, "config", cfg, full, config_cache, false);
        cJSON_Delete(cfg);
    }

    return outcome;
}

char *hw_payload_build(bool full_mode, const char *reduced_keys,
                       uint32_t reduced_s)
{
    cJSON *root = cJSON_CreateObject();

    if (root == NULL)
    {
        return NULL;
    }

    hw_push_built(); /* what was asked for until now is in this body */

    /* the configured `full` mode keeps no caches; `changed` diffs against
       the previous build */
    bool reduced = reduced_keys != NULL;

    if (reduced)
    {
        full_mode = true; /* the listed values, every time, no diff caches */
    }

    bool full = full_mode;
    char **status_cache = full_mode ? NULL : &s_prev_status;
    char **autopid_cache = full_mode ? NULL : &s_prev_autopid;
    char **config_cache = full_mode ? NULL : &s_prev_config;

    /* a fresh registration wants the complete state, not a diff */
    /* the autopid baseline survives a resync for one purpose: the values
       that went away since it still go out as null (a push nobody took
       is followed by a full one, which would otherwise lose them) */
    char *gone_base = NULL;

    if (s_resync && !reduced) /* a reduced push leaves it for the next full */
    {
        s_resync = false;
        if (s_forget_taken)
        {
            s_forget_taken = false;
            free(s_taken_autopid);
            s_taken_autopid = NULL;
        }
        if (!full_mode && s_taken_autopid != NULL)
        {
            gone_base = strdup(s_taken_autopid);
        }
        drop_prev_caches();
        full = true;
    }

    cJSON_AddNumberToObject(root, "schema", HW_PAYLOAD_SCHEMA);
    /* whole state (full mode or a resync): a value left out has none */
    cJSON_AddBoolToObject(root, "snapshot", full && !reduced);

    /* status */
    /* 2026-12-24: `snapshot` is true only when every section this mode
       normally carries was built (a failed build leaves a value out that a
       receiver would then read as gone); a GPS section without a fix is
       normal and does not count */
    hw_section_t outcome[3];            /* status, autopid_data, config */

    cJSON *status = hw_status_build();

    outcome[0] = (status != NULL) ? HW_SECTION_BUILT : HW_SECTION_FAILED;

    add_section(root, "status", status, full, status_cache, false);

    /* contract v2: status.device_id / fw_version / hw_version are
       guaranteed in EVERY push (identity check + update entity), and so is
       webhook_rev where the status has it (Home Assistant decides on this
       push alone whether its reply carries settings), and `sleep_state`
       (2026-12-01: two pushes may go out while the device goes to sleep, a
       regular one and the last one the sleep entry asks for; the second
       must say `sleeping` too, or Home Assistant reads a push without it
       as a device that is awake again), and `short_wake` (2026-12-10: it
       decides whether `awake` means that the car is back, and a push that
       said so and was lost must not leave the receiver with the old
       word). Diff mode drops unchanged keys, so overlay them from the
       fresh build. */
    cJSON *sent = cJSON_GetObjectItemCaseSensitive(root, "status");

    if (sent == NULL)
    {
        sent = cJSON_AddObjectToObject(root, "status");
    }

    if (sent != NULL && status != NULL)
    {
        for (size_t i = 0;
             i < sizeof(IDENTITY_KEYS) / sizeof(IDENTITY_KEYS[0]); i++)
        {
            if (cJSON_GetObjectItemCaseSensitive(sent,
                                                 IDENTITY_KEYS[i]) != NULL)
            {
                continue;
            }

            const cJSON *v = cJSON_GetObjectItemCaseSensitive(
                status, IDENTITY_KEYS[i]);

            if (v != NULL)
            {
                cJSON_AddItemToObject(sent, IDENTITY_KEYS[i],
                                      cJSON_Duplicate(v, true));
            }
        }
    }

    cJSON_Delete(status);

    /* autopid_data */
    cJSON *data = NULL;

    esp_err_t data_err = autopid_snapshot(&data);

    outcome[1] = hw_section_outcome(data_err, data != NULL);

    if (data_err != ESP_OK)
    {
        cJSON_Delete(data);
        data = NULL;
    }

    if (data != NULL)
    {
        hw_gone_after_full(data, gone_base);
        add_section(root, "autopid_data", data, full, autopid_cache, true);
        cJSON_Delete(data);
    }

    free(gone_base);

    /* config: not part of a reduced push */
    outcome[2] = reduced ? HW_SECTION_ABSENT
                         : add_config_section(root, full, config_cache);

    /* gps (contract §5.4 -> HA's device_tracker); omitted without a
       live fix */
    cJSON *gps = build_gps();

    if (gps != NULL && reduced && !hw_list_has(reduced_keys, "gps"))
    {
        cJSON_Delete(gps); /* the location is not among the chosen values */
        gps = NULL;
    }

    if (gps != NULL)
    {
        add_gps_section(root, gps, full);
    }

    if (reduced)
    {
        keep_listed(root, "status", reduced_keys, true);
        keep_listed(root, "autopid_data", reduced_keys, false);
    }

    /* `partial` (2026-12-24): "this push carries only some values by
       design"; a push that says so never says `snapshot` */
    bool snapshot;
    bool partial;
    uint32_t next_s;

    hw_push_markers(reduced, full && hw_snapshot_whole(full, outcome, 3),
                    reduced_s, &snapshot, &partial, &next_s);
    (void)cJSON_ReplaceItemInObjectCaseSensitive(
        root, "snapshot", cJSON_CreateBool(snapshot));

    if (partial)
    {
        cJSON_AddBoolToObject(root, "partial", true);
        /* 2026-12-24: the wait to the next push, for Home Assistant's
           "device gone" limit while pushes are partial */
        cJSON_AddNumberToObject(root, "next_s", (double)next_s);
    }

    char *body = cJSON_PrintUnformatted(root);

    cJSON_Delete(root);
    return body;
}
