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
#include <stdatomic.h>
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
/* the next reduced push carries the config tables (2026-12-24): at the
   start, on entering reduced mode, after a resync was asked for */
static atomic_bool s_red_config_due = true;
static uint32_t s_red_cfg_hash; /* of the config tables last sent (poster) */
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
    atomic_store(&s_red_config_due, true);
}

void hw_payload_config_due(void)
{
    atomic_store(&s_red_config_due, true);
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

/** The config tables as JSON (from the PSRAM cache: no flash), NULL when
 *  there are none; @p outcome says whether they were built. */
static cJSON *load_config(hw_section_t *outcome)
{
    char *cfg_json = NULL;

    esp_err_t cfg_err = autopid_config_json_dup(&cfg_json);
    cJSON *cfg = (cfg_err == ESP_OK && cfg_json != NULL)
                 ? cJSON_Parse(cfg_json) : NULL;

    /* no config at all (a device without a car profile) is not a failure;
       a config that did not parse is */
    *outcome = hw_section_outcome(cfg_err, cfg_json != NULL);

    if (*outcome == HW_SECTION_BUILT && cfg == NULL)
    {
        *outcome = HW_SECTION_FAILED;
    }

    free(cfg_json);
    return cfg;
}

/** The config tables for a reduced push, when they are due: asked for (the
 *  start, entering reduced mode, a resync, new `reduced_keys`) or changed
 *  since the last ones sent (a profile or config reload: autopid has no
 *  notification, so the text is compared by its hash). The flag is cleared
 *  only when the load is over, built or none to send; a load that failed
 *  (autopid not loaded yet, no memory, not JSON) leaves it for the next push. */
/* The config tables when due (NULL = not due or none to send). @p hash and
   @p settled say what to record once the body is cut: the hash covers the
   listed keys too, so tables cut for older keys are never taken for tables
   cut for the keys this build uses. */
static cJSON *reduced_config(const char *keys, uint32_t *hash_out,
                             bool *settled)
{
    bool asked = atomic_exchange(&s_red_config_due, false);
    char *json = NULL;
    esp_err_t err = autopid_config_json_dup(&json);
    uint32_t hash = hw_hash32(json) ^ (hw_hash32(keys) * 31u);
    hw_section_t outcome = hw_section_outcome(err, json != NULL);
    cJSON *cfg = NULL;

    *settled = false;
    *hash_out = hash;

    if (!hw_config_due(asked, hash, s_red_cfg_hash))
    {
        free(json);
        return NULL;
    }

    if (outcome == HW_SECTION_BUILT)
    {
        cfg = cJSON_Parse(json);

        if (cfg == NULL)
        {
            outcome = HW_SECTION_FAILED;
        }
    }

    free(json);
    *settled = hw_config_settled(outcome);

    if (!*settled)
    {
        atomic_store(&s_red_config_due, true);
    }

    return cfg;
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

    /* a reduced push leaves a resync for the next full push, and the
       config section goes in the first reduced push after it (2026-12-24) */
    if (hw_resync_taken(s_resync, reduced))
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
             i < HW_IDENTITY_N; i++)
        {
            if (cJSON_GetObjectItemCaseSensitive(sent,
                                                 HW_IDENTITY_KEYS[i]) != NULL)
            {
                continue;
            }

            const cJSON *v = cJSON_GetObjectItemCaseSensitive(
                status, HW_IDENTITY_KEYS[i]);

            if (v != NULL)
            {
                cJSON_AddItemToObject(sent, HW_IDENTITY_KEYS[i],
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

    /* gps (contract §5.4 -> HA's device_tracker); omitted without a
       live fix */
    cJSON *gps = build_gps();

    if (reduced)
    {
        /* the config tables only when due, cut to the listed values: the
           integration makes its entities from them */
        uint32_t hash = 0;
        bool settled = false;
        cJSON *cfg = reduced_config(reduced_keys, &hash, &settled);
        bool whole = hw_reduced_finish(root, reduced_keys, cfg, gps,
                                       reduced_s);

        if (settled && whole)
        {
            s_red_cfg_hash = hash; /* these tables went into this body */
        }
        else if (settled)
        {
            atomic_store(&s_red_config_due, true); /* cut short: again */
        }

        cJSON_Delete(cfg);
    }
    else
    {
        outcome[2] = HW_SECTION_ABSENT;

        cJSON *cfg = load_config(&outcome[2]);

        if (cfg != NULL)
        {
            add_section(root, "config", cfg, full, config_cache, false);
            cJSON_Delete(cfg);
        }

        if (gps != NULL)
        {
            add_gps_section(root, gps, full);
        }

        /* `partial` (2026-12-24): a reduced push says "only some values by
           design" and never `snapshot` */
        hw_apply_markers(root, false,
                         full && hw_snapshot_whole(full, outcome, 3), 0);
    }

    char *body = cJSON_PrintUnformatted(root);

    cJSON_Delete(root);
    return body;
}
