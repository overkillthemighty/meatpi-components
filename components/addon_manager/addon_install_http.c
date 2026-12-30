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
 * @file addon_install_http.c
 * @brief POST /api/addons/install (2026-12-29): the body is a .wca package.
 *        This file is the HTTP side only (moved out of addon_install.c
 *        2026-12-30): the 411, 413 and early 409 answers, reading the body
 *        into the install flow, the JSON answer. The checks, the staging
 *        and the swap are addon_install.c's.
 */
#include "addon_install_private.h"
#include "addon_disable.h"
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"

#include "http_server_manager.h"

#define CHUNK  1024

static const char *TAG = "addon_manager";

static const char *status_text(int status)
{
    return (status == 413) ? "413 Payload Too Large"
           : (status == 411) ? "411 Length Required"
           : (status == 409) ? "409 Conflict"
           : (status == 500) ? "500 Internal Server Error" : "400 Bad Request";
}

/* read what is left of the body so the answer can reach the sender */
static void drain(httpd_req_t *req, uint8_t *buf, size_t left)
{
    while (left > 0)
    {
        int r = httpd_req_recv(req, (char *)buf, (left < CHUNK) ? left : CHUNK);

        if (r <= 0)
        {
            return;
        }

        left -= (size_t)r;
    }
}

/* the body into the install flow: NULL, or a refusal (its status from
   addon_inst_status()); a lost connection sets *gone */
static const char *receive(httpd_req_t *req, addon_inst_t *in, uint8_t *buf,
                           bool *gone)
{
    size_t left = req->content_len;
    const char *bad = NULL;

    while (left > 0 && bad == NULL)
    {
        int r = httpd_req_recv(req, (char *)buf, (left < CHUNK) ? left : CHUNK);

        if (r <= 0)
        {
            *gone = true;
            return NULL;
        }

        left -= (size_t)r;
        bad = addon_inst_feed(in, buf, (size_t)r);
    }

    if (bad == NULL)
    {
        bad = addon_inst_finish(in);
    }

    if (bad != NULL)
    {
        drain(req, buf, left);
    }

    return bad;
}

static esp_err_t refuse(httpd_req_t *req, const addon_install_result_t *r)
{
    ESP_LOGW(TAG, "install refused: %s", r->error);
    return addon_send_error(req, status_text(r->status), r->error);
}

/* the package is staged: put it in place and answer */
static esp_err_t put_in_place(httpd_req_t *req, addon_inst_t *in)
{
    addon_install_result_t r = { 0 };

    if (addon_inst_commit(in, &r) != ESP_OK)
    {
        addon_inst_close(in);
        return refuse(req, &r);
    }

    addon_inst_close(in);

    char body[256];

    if (addon_wca_answer(body, sizeof(body), r.id, r.version, r.name, r.from,
                         r.upgrade, r.settings_kept) == 0)
    {
        return addon_send_error(req, "500 Internal Server Error",
                                "the add-on was installed: restart to start it");
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

static esp_err_t install(httpd_req_t *req)
{
    uint8_t *buf = heap_caps_malloc(CHUNK, MALLOC_CAP_SPIRAM);
    char who[40];
    addon_install_opts_t o = { .who = who };
    int status = 400;
    const char *bad = NULL;
    bool gone = false;

    if (buf == NULL)
    {
        return addon_send_error(req, "500 Internal Server Error", "oom");
    }

    http_server_manager_peer_text(req, who, sizeof(who)); /* 2026-12-29 */

    addon_inst_t *in = addon_inst_open(&o, &status, &bad);

    if (in == NULL)
    {
        heap_caps_free(buf);
        return addon_send_error(req, status_text(status), bad);
    }

    bad = receive(req, in, buf, &gone);
    heap_caps_free(buf);

    if (gone)
    {
        ESP_LOGW(TAG, "install: the connection was lost");
        addon_inst_close(in);
        return ESP_FAIL;                        /* nobody to answer        */
    }

    if (bad != NULL)
    {
        addon_install_result_t r = { 0 };

        (void)addon_inst_refused(&r, addon_inst_status(in), bad);
        addon_inst_close(in);                   /* the sentence is copied  */
        return refuse(req, &r);
    }

    return put_in_place(req, in);
}

esp_err_t addon_install_handler(httpd_req_t *req)
{
    char big[ADDON_WCA_MSG_LEN];

    /* 2026-12-29: the early refusals answer, then return ESP_FAIL. In
       ESP-IDF v6.1.1 (esp_http_server httpd_uri.c, httpd_sess.c) a handler
       that returns anything but ESP_OK ends httpd_sess_process() before
       httpd_req_delete(), and the socket is closed; with ESP_OK,
       httpd_req_delete() reads the rest of the body (remaining_len) into a
       purge buffer first, which for a 4 GB Content-Length would hold the
       server task for as long as the sender cares to send. The answer is
       already in the TCP buffer; a client that is still sending may see the
       reset first (the same as for the drain after a refusal in receive()) */
    if (req->content_len == 0)
    {
        (void)addon_send_error(req, status_text(411), ADDON_WCA_ERR_LENGTH);
        return ESP_FAIL;
    }

    if (req->content_len > ADDON_WCA_MAX)
    {
        snprintf(big, sizeof(big), ADDON_WCA_FMT_BIG,
                 (unsigned)(ADDON_WCA_MAX / 1024));
        (void)addon_send_error(req, status_text(413), big);
        return ESP_FAIL;
    }

    /* an uninstall or a disable at work could be under this add-on's folder */
    if (addon_manager_busy())
    {
        (void)addon_send_error(req, status_text(409), ADDON_ERR_BUSY);
        return ESP_FAIL;
    }

    if (!addon_install_claim())
    {
        (void)addon_send_error(req, status_text(409), ADDON_WCA_ERR_BUSY);
        return ESP_FAIL;
    }

    esp_err_t err = install(req);

    addon_install_release();
    return err;
}
