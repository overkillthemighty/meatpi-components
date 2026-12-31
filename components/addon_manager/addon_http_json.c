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
 * @file addon_http_json.c
 * @brief PURE: an add-on's part of GET /api/addons as JSON, written
 *        without cJSON into a buffer of the caller's. A part that does not
 *        fit is written again without the hooks, flagged, so the answer
 *        stays whole JSON. Host-tested.
 */
#include "addon_manager_private.h"
#include "addon_ble.h"
#include "addon_ble_conn.h"
#include "addon_disable.h"

#include <stdarg.h>
#include <stdio.h>
#include <string.h>

static void put(addon_out_t *o, const char *fmt, ...)
{
    va_list ap;

    if (o->len >= o->cap)
    {
        return;
    }

    va_start(ap, fmt);

    int w = vsnprintf(o->buf + o->len, o->cap - o->len, fmt, ap);

    va_end(ap);
    o->len = (w < 0) ? o->cap : o->len + (size_t)w;
}

/* a JSON string: quotes, backslashes and control characters escaped */
static void put_str(addon_out_t *o, const char *s)
{
    put(o, "\"");

    for (; s != NULL && *s != '\0'; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c == '"' || c == '\\')
        {
            put(o, "\\%c", c);
        }
        else if (c < 0x20)
        {
            put(o, "\\u%04x", c);
        }
        else
        {
            put(o, "%c", c);
        }
    }

    put(o, "\"");
}

static void put_addon(addon_out_t *o, const addon_info_t *a, bool first)
{
    put(o, "%s{\"id\":", first ? "" : ",");
    put_str(o, a->id);
    put(o, ",\"version\":");
    put_str(o, a->version);
    put(o, ",\"name\":");
    put_str(o, a->name);
    put(o, ",\"state\":\"%s\",\"reason\":\"%s\",\"detail\":",
        addon_state_name(a->state), addon_reason_name(a->reason));
    put_str(o, a->detail);

    if (a->state == ADDON_STATE_DISABLED)
    {
        /* (2026-12-24) a recovery hold is state skipped, not this; `restart` is the old
           limit (until the next boot) */
        put(o, ",\"disabled_by\":\"%s\"", addon_off_by_name(a->disabled_by));

        if (a->disabled_by == ADDON_OFF_CRASHES)
        {
            put(o, ",\"crashes_in_a_row\":%u", (unsigned)a->crashes_in_a_row);
        }
    }

    if (a->state == ADDON_STATE_INVALID && a->flag_saved)
    {
        /* refused at load with a disabled flag still on its folder: the
           page offers Enable to clear it (2026-12-24) */
        put(o, ",\"disabled_flag\":true");
    }

    /* 2026-12-29: whether POST /api/addons/<id>/restart would restart it */
    put(o, ",\"restartable\":%s", a->restartable ? "true" : "false");
    put(o, ",\"psram\":{\"used\":%u,\"peak\":%u,\"cap\":%u}",
        (unsigned)a->psram_used, (unsigned)a->psram_peak,
        (unsigned)a->psram_cap);
    put(o, ",\"cpu\":{\"class\":\"%s\",\"permille\":%u}",
        addon_cpu_class_name(a->cpu), (unsigned)a->cpu_permille);
    put(o, ",\"crashes\":%u,\"emits_dropped\":%u,\"actions_dropped\":%u,"
        "\"uptime_s\":%u", (unsigned)a->crashes, (unsigned)a->emits_dropped,
        (unsigned)a->actions_dropped, (unsigned)a->uptime_s);
    put(o, ",\"audits_dropped\":%u", (unsigned)a->audits_dropped);
    put(o, ",\"serial_errors\":%u", (unsigned)a->serial_errors);
    put(o, ",\"logger_dropped\":%u", (unsigned)a->logger_dropped);

    if (addon_perm_ble_state_ok(&a->perms))
    {
        /* (2026-12-28) its Bluetooth scan: the counts are of its last scan */
        put(o, ",\"ble\":{\"scanning\":%s,\"reports\":%u,\"dropped\":%u,"
            "\"errors\":%u", a->ble_scanning ? "true" : "false",
            (unsigned)a->ble_reports, (unsigned)a->ble_dropped,
            (unsigned)a->ble_errors);

        if (addon_perm_ble_connect_ok(&a->perms))
        {
            /* (2026-12-30) its connection */
            addon_json_ble_conn_fields(o, a->ble_connected, a->ble_connects,
                                       a->ble_connect_fails, a->ble_notifies_dropped);
        }

        put(o, "}");
    }

    put(o, ",\"permissions\":[");

    char name[24];

    for (unsigned i = 0; addon_perm_name(&a->perms, i, name, sizeof(name)); i++)
    {
        put(o, "%s\"%s\"", i ? "," : "", name); /* a-z 0-9 . : only */
    }

    put(o, "]");
}

/* what the add-on offers: its statuses, actions, values and settings */
static void put_hooks(addon_out_t *o, const addon_hooks_view_t *v)
{
    put(o, ",\"statuses\":[");

    for (uint8_t i = 0; i < v->n_status; i++)
    {
        put(o, "%s{\"id\":", i ? "," : "");
        put_str(o, v->status[i].id);
        put(o, ",\"label\":");
        put_str(o, v->status[i].label);
        put(o, ",\"ready\":%s}", v->status_on[i] ? "true" : "false");
    }

    put(o, "],\"actions\":[");

    for (uint8_t i = 0; i < v->n_actions; i++)
    {
        put(o, "%s{\"name\":", i ? "," : "");
        put_str(o, v->action[i]);
        put(o, ",\"label\":");
        put_str(o, v->action_label[i]);
        put(o, ",\"handler\":%s}", v->handler[i] ? "true" : "false");
    }

    put(o, "],\"values\":[");

    for (uint8_t i = 0; i < v->n_values; i++)
    {
        char text[ADDON_VAL_STR_LEN + 16];

        put(o, "%s{\"name\":", i ? "," : "");
        put_str(o, v->value[i].name);
        put(o, ",\"unit\":");
        put_str(o, v->value[i].unit);
        put(o, ",\"value\":");

        if (addon_val_render(&v->val[i], text, sizeof(text)) == ESP_OK)
        {
            put_str(o, text);
        }
        else
        {
            put(o, "null");             /* missing */
        }

        put(o, "}");
    }

    put(o, "],\"settings\":");

    if (v->settings[0] != '\0')
    {
        put_str(o, v->settings);
    }
    else
    {
        put(o, "null");
    }
}

void addon_json_ble_conn_fields(addon_out_t *o, bool connected, uint32_t connects,
                                uint32_t fails, uint32_t notifies_dropped)
{
    put(o, ",\"connected\":%s,\"connects\":%u,\"connect_fails\":%u,"
        "\"notifies_dropped\":%u", connected ? "true" : "false", (unsigned)connects,
        (unsigned)fails, (unsigned)notifies_dropped);
}

void addon_json_ble_check(addon_out_t *o, const addon_bc_finding_t *f, size_t n)
{
    put(o, ",\"ble_check\":[");

    for (size_t i = 0; i < n; i++)
    {
        put(o, "%s{\"level\":\"%s\",\"text\":", i == 0 ? "" : ",",
            addon_bc_level_name(f[i].level));
        put_str(o, f[i].text);
        put(o, "}");
    }

    put(o, "]");
}

addon_part_t addon_json_part(addon_out_t *o, const addon_info_t *a,
                             const addon_hooks_view_t *v, bool first)
{
    size_t start = o->len;

    put_addon(o, a, first);
    put_hooks(o, v);
    put(o, "}");

    if (o->len < o->cap)
    {
        return ADDON_PART_WHOLE;
    }

    /* past the buffer its JSON would be cut: back to where the part
       began (what was written before it is kept), the add-on without
       what it offers, flagged */
    o->len = start;
    put_addon(o, a, first);
    put(o, ",\"hooks_omitted\":true}");

    if (o->len < o->cap)
    {
        return ADDON_PART_NO_HOOKS;
    }

    o->len = start;
    return ADDON_PART_NONE;
}

