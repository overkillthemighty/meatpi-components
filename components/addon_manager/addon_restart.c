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
 * @file addon_restart.c
 * @brief Restart one add-on (2026-12-29): the addon_run side (stop, the
 *        settings read again, start) and POST /api/addons/<id>/restart.
 *        Also the park of a replaced folder, moved here from
 *        addon_manager.c to keep that file under 700 lines.
 */
#include <stdio.h>
#include <string.h>

#include "esp_http_server.h"
#include "esp_log.h"

#include "addon_restart.h"
#include "addon_uninstall.h"
#include "addon_wca.h"

static const char *TAG = "addon_manager";

/* set by addon_restart_one() (addon_run), read by the handler after the
   handshake: only one restart is under way (the engine's busy flag) */
static const char *volatile s_refused;
static char s_failed[192];              /* addon_restart_failed_text() */

/* 2026-12-29: an upgrade replaced the folder: the old VM may run on, but a
   start or a restart would read the new files before the restart the
   install asked for. Stopped, not crashed: nothing counts */
bool addon_park_replaced(addon_slot_t *s)
{
    char ver[ADDON_VERSION_LEN];
    char detail[ADDON_DETAIL_LEN];

    addon_lock();
    memcpy(ver, s->replaced, sizeof(ver));
    addon_unlock();

    if (ver[0] == '\0')
    {
        return false;
    }

    snprintf(detail, sizeof(detail), ADDON_WCA_FMT_REPLACED, ver);
    s->restart_ms = 0;
    addon_set_state(s, ADDON_STATE_STOPPED, ADDON_REASON_NONE, detail);
    ESP_LOGI(TAG, "%s: %s", s->man.id, detail);
    return true;
}

void addon_restart_input(const addon_slot_t *s, addon_restart_in_t *in)
{
    addon_lock();
    in->state = s->state;
    in->reason = s->reason;
    in->off_by = s->off_by;
    in->replaced = (s->replaced[0] != '\0');
    addon_unlock();
    in->no_task = !addon_manager_has_task();
    in->sleep_pending = addon_manager_sleep_pending();
}

const char *addon_restart_refused(void)
{
    return s_refused;
}

const char *addon_restart_failed(void)
{
    return s_failed;
}

/* addon_run: the state may have changed since the HTTP check, so it is
   looked at again; a refused restart does nothing. The crash counters are
   not touched: a user's restart is no crash. The add-on's own start is its
   boot (Coding Standard 4.2): its settings are read when it starts. */
void addon_restart_one(addon_slot_t *s)
{
    addon_restart_in_t in;

    s_failed[0] = '\0';
    addon_restart_input(s, &in);
    s_refused = addon_restart_refusal(&in);

    if (s_refused != NULL)
    {
        return;
    }

    addon_stop_one(s, ADDON_REASON_NONE);

    /* a stop for sleep asked for meanwhile: no start, or it would wait
       for this add-on's main run (review, 2026-12-29) */
    if (addon_manager_sleep_pending())
    {
        addon_set_state(s, ADDON_STATE_STOPPED, ADDON_REASON_SLEEP, "");
        snprintf(s_failed, sizeof(s_failed), "%s", ADDON_ERR_RESTART_SLEEP);
        ESP_LOGW(TAG, "%s: restart by request: stopped, not started (sleep)",
                 s->man.id);
        return;
    }

    (void)addon_settings_reload(addon_slot_index(s));
    addon_start_unless_replaced(s);

    /* the real outcome: only a running add-on has restarted (it may be
       parked on a replaced folder, refused at its load, or have crashed in
       its main run) */
    char detail[ADDON_DETAIL_LEN];

    addon_lock();

    addon_state_t st = s->state;

    memcpy(detail, s->detail, sizeof(detail));
    addon_unlock();

    if (st == ADDON_STATE_RUNNING)
    {
        ESP_LOGI(TAG, "%s restarted by request (settings read again)",
                 s->man.id);
        return;
    }

    (void)addon_restart_failed_text(s_failed, sizeof(s_failed), st, detail);
    ESP_LOGW(TAG, "%s: restart by request: it did not start again (%s)",
             s->man.id, detail[0] != '\0' ? detail : addon_state_name(st));
}

static addon_slot_t *find_slot(const char *id)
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

static esp_err_t answer(httpd_req_t *req, const addon_slot_t *s)
{
    char body[96];

    addon_lock();

    addon_state_t st = s->state;

    addon_unlock();

    if (addon_op_json(body, sizeof(body), s->dir, st, 0) == 0)
    {
        return addon_send_error(req, "500 Internal Server Error", "oom");
    }

    httpd_resp_set_status(req, "200 OK");
    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

esp_err_t addon_restart_handler(httpd_req_t *req, const char *id)
{
    addon_slot_t *s = find_slot(id);

    if (s == NULL)
    {
        return addon_send_error(req, "404 Not Found", ADDON_ERR_NO_ADDON);
    }

    addon_restart_in_t in;

    addon_restart_input(s, &in);

    const char *why = addon_restart_refusal(&in);

    if (why != NULL)
    {
        return addon_send_error(req, "409 Conflict", why);
    }

    esp_err_t err = addon_manager_restart(addon_slot_index(s));

    if (err == ESP_ERR_INVALID_STATE)
    {
        return addon_send_error(req, "409 Conflict", ADDON_ERR_BUSY);
    }

    if (err == ESP_ERR_TIMEOUT)
    {
        return addon_send_error(req, "500 Internal Server Error",
                                ADDON_ERR_RESTART_TIMEOUT);
    }

    if (err != ESP_OK)
    {
        return addon_send_error(req, "500 Internal Server Error",
                                ADDON_ERR_RESTART_NOT_QUEUED);
    }

    if (addon_restart_refused() != NULL)
    {
        /* its state changed on the way: addon_run declined */
        return addon_send_error(req, "409 Conflict", addon_restart_refused());
    }

    if (addon_restart_failed()[0] != '\0')
    {
        /* it was stopped and did not come back: on the record too */
        addon_off_audit(s->man.id, ADDON_AUDIT_RESTART_FAILED, req);
        return addon_send_error(req, "500 Internal Server Error",
                                addon_restart_failed());
    }

    addon_off_audit(s->man.id, ADDON_AUDIT_RESTARTED, req);
    return answer(req, s);
}
