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
 * @file ha_webhooks_filter.c
 * @brief PURE (2026-12-24): what a reduced push keeps of its sections.
 *        The status section always keeps the keys a receiver and the device's
 *        own callers rely on (identity, the sleep state, the battery alerts:
 *        ha_webhooks_pushed() tells a battery alert that Home Assistant took
 *        the status of that moment, so that status must still say it); the
 *        rest of the status and `autopid_data` keep the listed names only; the
 *        `gps` section goes with the entry `gps`; the config section, when it
 *        is due, is cut to the parameters whose names are listed. Then the
 *        markers: `partial`, `next_s`, never `snapshot`. Host-tested.
 */
#include <string.h>

#include "ha_webhooks_private.h"

const char *const HW_IDENTITY_KEYS[HW_IDENTITY_N] =
{ "device_id", "fw_version", "hw_version", "fw_update_available",
  "webhook_rev", "sleep_state", "short_wake", "addon_update_available" };

void hw_status_addon_keys(cJSON *status, ha_webhooks_addon_provider_t fn)
{
    bool available = false;
    int count = 0;
    char names[HA_WEBHOOKS_ADDON_NAMES_LEN] = "";

    if (status == NULL || fn == NULL || !fn(&available, &count, names, sizeof(names)))
    {
        return;
    }

    cJSON_AddBoolToObject(status, "addon_update_available", available);
    cJSON_AddNumberToObject(status, "addon_updates", (double)count);
    cJSON_AddStringToObject(status, "addon_updates_list", names);
}

/* kept in every reduced push besides the identity keys: the sleep entry's
   words and the battery alerts (status_sleep_keys, ha_webhooks_status.c) */
static const char *const EXTRA_KEYS[] =
{ "sleep_cause", "sleep_in_s", "keep_awake_s", "wake_after_s",
  "battery_low", "battery_low_last_v", "battery_low_last_time",
  "battery_protect", "battery_protect_v", "battery_protect_time" };

bool hw_always_key(const char *name)
{
    for (size_t i = 0; i < HW_IDENTITY_N; i++)
    {
        if (strcmp(name, HW_IDENTITY_KEYS[i]) == 0)
        {
            return true;
        }
    }

    for (size_t i = 0; i < sizeof(EXTRA_KEYS) / sizeof(EXTRA_KEYS[0]); i++)
    {
        if (strcmp(name, EXTRA_KEYS[i]) == 0)
        {
            return true;
        }
    }

    return false;
}

void hw_keep_listed(cJSON *root, const char *name, const char *keys,
                    bool always)
{
    cJSON *section = cJSON_GetObjectItemCaseSensitive(root, name);
    cJSON *it = section != NULL ? section->child : NULL;

    while (it != NULL)
    {
        cJSON *next = it->next;

        if (it->string != NULL && !hw_list_has(keys, it->string) &&
            !(always && hw_always_key(it->string)))
        {
            cJSON_DeleteItemFromObjectCaseSensitive(section, it->string);
        }

        it = next;
    }

    if (!always && section != NULL && cJSON_GetArraySize(section) == 0)
    {
        cJSON_DeleteItemFromObjectCaseSensitive(root, name);
    }
}

/* of a pids[] / filters[] list: the entries with a listed parameter, each
   cut to those parameters */
static cJSON *filter_list(const cJSON *list, const char *keys, bool *whole)
{
    cJSON *out = cJSON_CreateArray();
    const cJSON *entry;

    if (out == NULL)
    {
        return NULL;
    }

    cJSON_ArrayForEach(entry, list)
    {
        const cJSON *params = cJSON_GetObjectItemCaseSensitive(entry,
                                                               "parameters");
        cJSON *kept = cJSON_CreateArray();
        const cJSON *prm;

        if (kept == NULL)
        {
            *whole = false;
            break;
        }

        cJSON_ArrayForEach(prm, params)
        {
            const cJSON *pn = cJSON_GetObjectItemCaseSensitive(prm, "name");

            if (cJSON_IsString(pn) && hw_list_has(keys, pn->valuestring))
            {
                cJSON *dup = cJSON_Duplicate(prm, true);

                if (dup != NULL)
                {
                    cJSON_AddItemToArray(kept, dup);
                }
                else
                {
                    *whole = false;
                }
            }
        }

        if (cJSON_GetArraySize(kept) > 0)
        {
            cJSON *copy = cJSON_Duplicate(entry, true);

            if (copy == NULL)
            {
                cJSON_Delete(kept); /* out of memory: this entry is left out */
                *whole = false;
                continue;
            }

            if (!cJSON_ReplaceItemInObjectCaseSensitive(copy, "parameters",
                                                        kept))
            {
                cJSON_Delete(kept); /* out of memory: this entry is left out */
                cJSON_Delete(copy);
                *whole = false;
                continue;
            }

            cJSON_AddItemToArray(out, copy);
        }
        else
        {
            cJSON_Delete(kept);
        }
    }

    return out;
}

/* hands a non-empty list to out; one that cannot be added is short */
static void add_list(cJSON *out, const char *name, cJSON *list, bool *whole)
{
    if (cJSON_GetArraySize(list) == 0)
    {
        cJSON_Delete(list);
        return;
    }

    if (!cJSON_AddItemToObject(out, name, list))
    {
        cJSON_Delete(list); /* out of memory for the key */
        *whole = false;
    }
}

cJSON *hw_config_filtered(const cJSON *cfg, const char *keys, bool *whole)
{
    bool ok = true;

    if (whole != NULL)
    {
        *whole = true;
    }

    if (!cJSON_IsObject(cfg))
    {
        return NULL;
    }

    cJSON *out = cJSON_CreateObject();
    const cJSON *pl = cJSON_GetObjectItemCaseSensitive(cfg, "pids");
    const cJSON *fl = cJSON_GetObjectItemCaseSensitive(cfg, "filters");
    cJSON *pids = filter_list(pl, keys, &ok);
    cJSON *filters = filter_list(fl, keys, &ok);

    /* a list that was there but could not be copied at all is short too */
    if (out == NULL || (pl != NULL && pids == NULL)
        || (fl != NULL && filters == NULL))
    {
        ok = false;
    }

    if (out == NULL)
    {
        cJSON_Delete(pids); /* NULL-safe: out of memory */
        cJSON_Delete(filters);
    }
    else
    {
        add_list(out, "pids", pids, &ok);
        add_list(out, "filters", filters, &ok);
    }

    if (whole != NULL)
    {
        *whole = ok;
    }

    if (out == NULL)
    {
        return NULL;
    }

    if (cJSON_GetArraySize(out) == 0)
    {
        cJSON_Delete(out); /* nothing listed is in the tables */
        return NULL;
    }

    return out;
}

void hw_apply_markers(cJSON *root, bool reduced, bool whole,
                      uint32_t reduced_s)
{
    bool snapshot;
    bool partial;
    uint32_t next_s;

    hw_push_markers(reduced, whole, reduced_s, &snapshot, &partial, &next_s);
    (void)cJSON_ReplaceItemInObjectCaseSensitive(
        root, "snapshot", cJSON_CreateBool(snapshot));

    if (partial)
    {
        cJSON_AddBoolToObject(root, "partial", true);
        cJSON_AddNumberToObject(root, "next_s", (double)next_s);
    }
}

bool hw_reduced_finish(cJSON *root, const char *keys, const cJSON *cfg,
                       cJSON *gps, uint32_t reduced_s)
{
    bool whole = true;

    hw_keep_listed(root, "status", keys, true);
    hw_keep_listed(root, "autopid_data", keys, false);

    if (gps != NULL)
    {
        if (hw_list_has(keys, "gps"))
        {
            cJSON_AddItemToObject(root, "gps", gps);
        }
        else
        {
            cJSON_Delete(gps); /* the location is not a chosen value */
        }
    }

    cJSON *c = (cfg != NULL) ? hw_config_filtered(cfg, keys, &whole) : NULL;

    if (c != NULL && !cJSON_AddItemToObject(root, "config", c))
    {
        cJSON_Delete(c);
        whole = false;
    }

    hw_apply_markers(root, true, false, reduced_s);
    return whole;
}
