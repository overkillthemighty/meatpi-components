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
 * @file addon_disable.c
 * @brief Disable and enable an add-on (2026-12-24): the flag file in its
 *        folder, POST /api/addons/<id>/disable and /enable, the engine's
 *        own disable after `auto_disable_crashes` crashes in a row, the
 *        records in the security log, and the setting itself (section
 *        `addons`, not `addon_manager`: a section named addon_<word> is
 *        taken for the saved settings of an add-on called <word>).
 *
 * The rules are pure, in addon_disable_core.c.
 *
 * Disable stops a running add-on at once (the removal's stop path: the
 * addon_run task does it, 9 s at worst). An add-on that is off at boot has
 * only its settings registered, so its saved settings stay readable and
 * editable, and a rule that names its actions, statuses or events finds
 * nothing and loads off with the same W line as for an add-on that is not
 * installed (event_manager: "unknown action"). Enable does not start it
 * live: the add-ons' registrations are made once, at boot.
 */
#include "addon_disable.h"
#include "addon_ble_pick.h"
#include "addon_wca.h"
#include "addon_restart.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "filesystem.h"
#include "http_server_manager.h"
#include "security_log.h"
#include "settings_manager.h"

static const char *TAG = "addon_manager";

static int s_limit = ADDON_AUTO_DISABLE_DEFAULT;    /* internal: one int */
static int s_ui_kb = ADDON_UI_KB_DEFAULT;

int addon_auto_limit(void)
{
    return s_limit;
}

size_t addon_ui_max(void)
{
    return (size_t)s_ui_kb * 1024;
}

/* ---- the setting, applied at boot like every settings section ---------- */

static esp_err_t apply_settings(const cJSON *settings)
{
    const cJSON *it = cJSON_GetObjectItemCaseSensitive(
        settings, "auto_disable_crashes");
    int v = ADDON_AUTO_DISABLE_DEFAULT;

    if (cJSON_IsNumber(it))
    {
        v = (it->valueint < 0) ? 0
            : (it->valueint > ADDON_AUTO_DISABLE_MAX)
              ? ADDON_AUTO_DISABLE_MAX : it->valueint;
    }

    s_limit = v;

    /* ui.json is streamed, never held: the cap only bounds a page's load */
    it = cJSON_GetObjectItemCaseSensitive(settings, "ui_max_kb");
    v = ADDON_UI_KB_DEFAULT;

    if (cJSON_IsNumber(it))
    {
        v = (it->valueint < ADDON_UI_KB_MIN) ? ADDON_UI_KB_MIN
            : (it->valueint > ADDON_UI_KB_MAX) ? ADDON_UI_KB_MAX : it->valueint;
    }

    s_ui_kb = v;
    return ESP_OK;
}

esp_err_t addon_disable_register_settings(void)
{
    static const settings_field_t FIELDS[] =
    {
        SETTINGS_INT("auto_disable_crashes", 0, ADDON_AUTO_DISABLE_MAX,
                     ADDON_AUTO_DISABLE_DEFAULT),
        SETTINGS_INT("ui_max_kb", ADDON_UI_KB_MIN, ADDON_UI_KB_MAX,
                     ADDON_UI_KB_DEFAULT),
    };
    static const settings_descriptor_t DESC =
    {
        .name = "addons",
        .version = 1,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = apply_settings,
    };

    return settings_manager_register(&DESC);
}

/* ---- the flag file ------------------------------------------------------ */

static void flag_path(char *out, size_t cap, const char *dir)
{
    snprintf(out, cap, ADDON_ROOT "/%s/" ADDON_FLAG_FILE, dir);
}

bool addon_off_load(addon_slot_t *s)
{
    char path[sizeof(ADDON_ROOT) + ADDON_ID_LEN + sizeof(ADDON_FLAG_FILE) + 2];
    char text[ADDON_FLAG_MAX];
    size_t len = 0;
    addon_flag_t f;

    flag_path(path, sizeof(path), s->dir);

    if (!filesystem_exists(path))
    {
        return false;
    }

    if (filesystem_read(path, text, sizeof(text) - 1, &len) != ESP_OK)
    {
        len = 0;                    /* unreadable: still off, by the user */
    }

    addon_flag_parse(text, len, &f);
    s->off_by = (uint8_t)f.by;
    s->off_saved = true;
    s->crashes.total = f.crashes;

    if (f.by == ADDON_OFF_CRASHES)
    {
        s->streak.n = f.streak;         /* the crashes in a row that tripped it */
    }

    s->reason = f.reason;
    snprintf(s->detail, sizeof(s->detail), "%s", f.detail);
    return true;
}

bool addon_folder_has_manifest(addon_slot_t *s)
{
    char path[sizeof(ADDON_ROOT) + ADDON_ID_LEN + sizeof(ADDON_WCA_MANIFEST) + 2];

    snprintf(path, sizeof(path), ADDON_ROOT "/%s/" ADDON_WCA_MANIFEST, s->dir);

    if (filesystem_exists(path))
    {
        return true;
    }

    if (!s->gone_warned)
    {
        s->gone_warned = true;
        ESP_LOGW(TAG, "%s: its folder has no manifest.json: nothing is "
                 "written into it", s->dir);
    }

    return false;
}

esp_err_t addon_off_save(addon_slot_t *s)
{
    char path[sizeof(ADDON_ROOT) + ADDON_ID_LEN + sizeof(ADDON_FLAG_FILE) + 2];
    char text[ADDON_FLAG_MAX];
    addon_flag_t f = { .by = (addon_off_by_t)s->off_by };

    addon_lock();
    f.crashes = s->crashes.total;
    f.streak = (f.by == ADDON_OFF_CRASHES) ? s->streak.n : 0;
    f.reason = s->reason;
    snprintf(f.detail, sizeof(f.detail), "%s", s->detail);
    addon_unlock();

    size_t n = addon_flag_format(&f, text, sizeof(text));

    if (n == 0)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    flag_path(path, sizeof(path), s->dir);
    addon_folder_lock();                /* 2026-12-29: blocking, see the .h */

    esp_err_t err = addon_folder_has_manifest(s)
                    ? filesystem_write(path, text, n) : ESP_ERR_NOT_FOUND;

    addon_folder_unlock();

    if (err == ESP_OK)
    {
        s->off_saved = true;
    }

    return err;
}

static esp_err_t off_clear(addon_slot_t *s)
{
    char path[sizeof(ADDON_ROOT) + ADDON_ID_LEN + sizeof(ADDON_FLAG_FILE) + 2];
    esp_err_t err;

    flag_path(path, sizeof(path), s->dir);
    addon_folder_lock();
    err = filesystem_delete(path);
    addon_folder_unlock();
    return (err == ESP_ERR_NOT_FOUND) ? ESP_OK : err;
}

void addon_off_audit(const char *id, addon_audit_t what, struct httpd_req *req)
{
    char detail[SECURITY_LOG_DETAIL_LEN];
    char who[40] = "";

    (void)addon_state_detail(detail, sizeof(detail), id, what);

    if (req != NULL)
    {
        http_server_manager_peer_text(req, who, sizeof(who));
    }

    security_log_event(SECURITY_LOG_ADDON_STATE,
                       req != NULL ? SECURITY_LOG_VIA_HTTP
                                   : SECURITY_LOG_VIA_DEVICE, who, detail);
}

/* ---- the engine's own disable (addon_run, from addon_crash) ------------ */

void addon_auto_disable(addon_slot_t *s)
{
    /* off_by and reason are set by the caller (addon_crash.c) */
    bool saved = (addon_off_save(s) == ESP_OK);

    if (!saved)
    {
        /* off until the next boot at least: the state says it */
        ESP_LOGW(TAG, "%s: its disabled flag could not be saved", s->man.id);
    }

    addon_off_audit(s->man.id, saved ? ADDON_AUDIT_AUTO_DISABLED
                                     : ADDON_AUDIT_AUTO_UNSAVED, NULL);
}

/* ---- POST /api/addons/<id>/disable | enable ------------------------------ */

static const char *status_text(int status)
{
    return (status == 404) ? "404 Not Found"
           : (status == 409) ? "409 Conflict" : "200 OK";
}

static addon_slot_t *find_any(const char *id)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) == 0)
        {
            return s;
        }
    }

    return NULL;
}

static esp_err_t answer(httpd_req_t *req, const addon_slot_t *s, int restart)
{
    char body[96];

    addon_lock();

    addon_state_t st = s->state;

    addon_unlock();

    if (addon_op_json(body, sizeof(body), s->dir, st, restart) == 0)
    {
        return addon_send_error(req, "500 Internal Server Error", "oom");
    }

    httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* a disable that is not made: its off state and flag as they were */
static void rollback(addon_slot_t *s, uint8_t was, bool was_saved,
                     bool delete_flag)
{
    if (delete_flag)
    {
        (void)off_clear(s);
    }

    addon_lock();
    s->off_by = was;
    s->off_saved = was_saved;
    addon_unlock();
}

static esp_err_t do_disable(httpd_req_t *req, addon_slot_t *s,
                            const addon_op_plan_t *plan)
{
    if (!plan->persist)
    {
        return answer(req, s, -1);
    }

    /* 2026-12-29: before off_by or the flag are touched: a restart under way
       would decline on them and the stop below would find busy and roll
       back */
    if (addon_manager_busy())
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_BUSY);
    }

    /* the intent first (2026-12-24): the flag, then the stop. A stop that
       times out leaves the add-on off after a restart, and the queued stop
       finds its flag */
    /* what this call changes is put back as it was when it is not made; the
       flag file is deleted only if this call wrote it (a disable of an
       add-on that has one is a no-op, so it is always this call) */
    uint8_t was = s->off_by;
    bool was_saved = s->off_saved;

    /* 2026-12-29: the folder lock only around the flag's write: the stop
       below waits for the addon_run task, which takes this lock itself */
    if (!addon_folder_trylock())
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_FILES_BUSY);
    }

    addon_lock();
    s->off_by = ADDON_OFF_USER;
    addon_unlock();

    esp_err_t saved = addon_off_save(s);

    addon_folder_unlock();

    if (saved != ESP_OK)
    {
        rollback(s, was, was_saved, false);
        addon_off_audit(s->man.id, ADDON_AUDIT_DISABLE_UNSAVED, req);
        return addon_send_error(req, "500 Internal Server Error",
                                ADDON_ERR_FLAG_WRITE);
    }

    esp_err_t err = addon_manager_disable(addon_slot_index(s));

    if (err == ESP_ERR_INVALID_STATE || err == ESP_FAIL)
    {
        /* another stop got there first, or this one was never queued: the
           stop did not start, so this disable is not made */
        rollback(s, was, was_saved, !was_saved);
        return (err == ESP_FAIL)
            ? addon_send_error(req, "500 Internal Server Error",
                               ADDON_ERR_NOT_QUEUED)
            : addon_send_error(req, "409 Conflict", ADDON_ERR_BUSY);
    }

    addon_off_audit(s->man.id, ADDON_AUDIT_DISABLED, req);

    if (err != ESP_OK)
    {
        return addon_send_error(req, "500 Internal Server Error",
                                ADDON_ERR_STOP);
    }

    ESP_LOGI(TAG, "%s disabled by a user%s", s->man.id,
             plan->stop ? " (it was stopped)" : "");
    return answer(req, s, -1);
}

static esp_err_t do_enable(httpd_req_t *req, addon_slot_t *s,
                           const addon_op_plan_t *plan)
{
    if (plan->persist)
    {
        if (!addon_folder_trylock())            /* 2026-12-29 */
        {
            return addon_send_error(req, "409 Conflict", ADDON_ERR_FILES_BUSY);
        }

        esp_err_t cleared = off_clear(s);

        addon_folder_unlock();

        if (cleared != ESP_OK)
        {
            return addon_send_error(req, "500 Internal Server Error",
                                    ADDON_ERR_FLAG_CLEAR);
        }

        addon_manager_enabled(s);
        addon_off_audit(s->man.id, ADDON_AUDIT_ENABLED, req);
        ESP_LOGI(TAG, "%s enabled: it starts after a restart", s->man.id);
    }

    return answer(req, s, plan->restart_needed ? 1 : 0);
}

esp_err_t addon_toggle_handler(httpd_req_t *req)
{
    char id[32];
    const char *query;
    addon_route_t route = addon_route_parse(req->uri, id, sizeof(id), &query);

    /* 2026-12-29: POST /api/addons/install, the .wca package */
    if (route == ADDON_ROUTE_INSTALL)
    {
        return addon_install_handler(req);
    }

    /* 2026-12-31: the device picker's search starts */
    if (route == ADDON_ROUTE_FIND)
    {
        return addon_pick_post(req, id);
    }

    if (route != ADDON_ROUTE_DISABLE && route != ADDON_ROUTE_ENABLE &&
        route != ADDON_ROUTE_RESTART)
    {
        return addon_send_error(req, "404 Not Found", "no such route");
    }

    if (!addon_id_ok(id))
    {
        return addon_send_error(req, "400 Bad Request", ADDON_ERR_ID);
    }

    /* 2026-12-29: restart one add-on, addon_restart.c */
    if (route == ADDON_ROUTE_RESTART)
    {
        return addon_restart_handler(req, id);
    }

    addon_op_t op = (route == ADDON_ROUTE_DISABLE) ? ADDON_OP_DISABLE
                                                   : ADDON_OP_ENABLE;
    addon_slot_t *s = find_any(id);
    addon_state_t st = ADDON_STATE_INVALID;
    bool saved = false;
    bool going_off = false;

    if (s != NULL)
    {
        addon_lock();
        st = s->state;
        saved = s->off_saved;
        /* the engine's own disable is in flight (addon_crash.c sets off_by
           before it publishes the state). A user's disable is the busy flag,
           which the plan refuses before this; nothing else sets it, so an
           enable is never held for a stop that is not running */
        going_off = (s->off_by == ADDON_OFF_CRASHES) &&
                    (st == ADDON_STATE_RUNNING || st == ADDON_STATE_CRASHED);
        addon_unlock();
    }

    addon_op_plan_t plan = addon_op_plan(op, s != NULL, st, saved,
                                         addon_manager_busy(), going_off);

    if (plan.error != NULL)
    {
        return addon_send_error(req, status_text(plan.status), plan.error);
    }

    return (op == ADDON_OP_DISABLE) ? do_disable(req, s, &plan)
                                    : do_enable(req, s, &plan);
}

/* a disabled add-on is never touched by addon_run: no message to it */
void addon_manager_enabled(addon_slot_t *s)
{
    addon_lock();
    s->off_by = ADDON_OFF_NONE;
    s->off_saved = false;
    s->streak.n = 0;
    addon_unlock();

    if (s->state == ADDON_STATE_DISABLED)
    {
        addon_set_state(s, ADDON_STATE_ENABLED, s->reason, s->detail);
    }
}
