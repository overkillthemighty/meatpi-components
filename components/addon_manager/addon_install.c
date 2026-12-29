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
 * @file addon_install.c
 * @brief POST /api/addons/install (2026-12-29): the body is a .wca package
 *        (a ustar archive, addon_wca_core.c reads it). The package is
 *        checked completely, written to /data/addons/.inst, and swapped in
 *        with one rename, so a bad or cut-off upload never leaves a
 *        half-installed add-on. An upgrade keeps the files the device
 *        wrote (kv.json, the `disabled` flag, anything else that is not
 *        manifest.json, ui.json or a .be file). A running add-on of the
 *        same id keeps its old code until the next restart.
 *
 *        Boot recovery (addon_install_recover, addon_install_recover.c): an
 *        interrupted swap is finished or undone before the folder scan.
 */
#include "addon_manager_private.h"
#include "addon_uninstall.h"
#include "addon_disable.h"
#include "addon_wca.h"

#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include "esp_app_desc.h"
#include "esp_heap_caps.h"
#include "esp_http_server.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "filesystem.h"
#include "http_server_manager.h"
#include "security_log.h"
#include "settings_manager.h"

#define INST_DIR  ADDON_INST_DIR
#define CHUNK     1024
#define KEEP_MAX  32            /* the device's own files of one add-on    */
/* sized from the known buffers, for -Werror=format-truncation */
#define DIR_LEN   (sizeof(ADDON_ROOT) + ADDON_ID_LEN + 2)
#define PATH_LEN  (DIR_LEN + ADDON_WCA_NAME_LEN + 2)
#define OLD_LEN   (DIR_LEN + sizeof(ADDON_OLD_PREFIX))

static const char *TAG = "addon_manager";
static atomic_bool s_busy;

typedef struct
{
    addon_wca_t           w;
    addon_manifest_t      man;
    filesystem_wstream_t *ws;
    int                   status;                   /* of the refusal      */
    char                  err[ADDON_WCA_MSG_LEN + 64];
    char                  id[ADDON_ID_LEN];
    char                  version[ADDON_VERSION_LEN];
    char                  name[ADDON_NAME_LEN];
    char                  main[ADDON_MAIN_LEN];
    char                  from[ADDON_VERSION_LEN];  /* the old version     */
    char                  keep[KEEP_MAX][ADDON_WCA_NAME_LEN];
    size_t                n_keep;
    bool                  keep_over;                /* more than we hold   */
    size_t                n_dirs;                   /* add-on folders      */
    uint8_t               buf[CHUNK];
    char                  mtext[ADDON_MANIFEST_MAX + 1];
} inst_t;

/* ---- the files of the package ----------------------------------------- */

static const char *io_fail(inst_t *in)
{
    in->status = 500;
    return ADDON_WCA_ERR_WRITE;
}

/* manifest.json is whole: parse it, judge the id and the firmware */
static const char *take_manifest(inst_t *in)
{
    char why[ADDON_WCA_MSG_LEN];
    size_t len;
    const char *text = addon_wca_manifest(&in->w, &len);

    if (addon_manifest_parse(text, len, &in->man, why, sizeof(why)) != ESP_OK)
    {
        snprintf(in->err, sizeof(in->err), ADDON_WCA_ERR_MANIFEST "%s", why);
        return in->err;
    }

    if (strcmp(in->man.id, "install") == 0)
    {
        return ADDON_WCA_ERR_RESERVED;      /* /api/addons/install is a route */
    }

    const char *running = esp_app_get_description()->version;
    addon_wca_err_t fw = addon_wca_firmware_ok(in->man.firmware, running);

    if (fw != ADDON_WCA_OK)
    {
        return addon_wca_text(fw, in->man.firmware, running, in->err,
                              sizeof(in->err));
    }

    snprintf(in->id, sizeof(in->id), "%s", in->man.id);
    snprintf(in->version, sizeof(in->version), "%s", in->man.version);
    snprintf(in->name, sizeof(in->name), "%s", in->man.name);
    snprintf(in->main, sizeof(in->main), "%s", in->man.main);
    return NULL;
}

static const char *cb_begin(void *ctx, const char *name, size_t size)
{
    inst_t *in = ctx;
    char path[PATH_LEN];

    (void)size;
    snprintf(path, sizeof(path), INST_DIR "/%s", name);
    in->ws = NULL;
    return (filesystem_write_open(path, &in->ws) == ESP_OK) ? NULL
                                                            : io_fail(in);
}

static const char *cb_data(void *ctx, const uint8_t *d, size_t n)
{
    inst_t *in = ctx;

    return (filesystem_write_chunk(in->ws, d, n) == ESP_OK) ? NULL
                                                            : io_fail(in);
}

static const char *cb_end(void *ctx, const char *name)
{
    inst_t *in = ctx;
    esp_err_t err = filesystem_write_commit(in->ws);

    in->ws = NULL;

    if (err != ESP_OK)
    {
        return io_fail(in);
    }

    return (strcmp(name, ADDON_WCA_MANIFEST) == 0) ? take_manifest(in) : NULL;
}

static const addon_wca_ops_t OPS = { cb_begin, cb_data, cb_end };

/* ---- the folders --------------------------------------------------------- */

static void clean(inst_t *in)
{
    if (in != NULL && in->ws != NULL)
    {
        filesystem_write_abort(in->ws);
        in->ws = NULL;
    }

    if (filesystem_exists(INST_DIR))
    {
        (void)filesystem_delete_tree(INST_DIR, NULL);
    }
}

static esp_err_t on_dir(const char *name, bool is_dir, size_t size, void *ctx)
{
    inst_t *in = ctx;

    (void)size;

    /* 2026-12-29: install is no add-on's folder (the scan skips it too) */
    if (is_dir && name[0] != '.' && addon_id_ok(name) &&
        strcmp(name, "install") != 0)
    {
        in->n_dirs++;
    }

    return ESP_OK;
}

/* the old folder's files that are not a package's kind: to keep */
static esp_err_t on_old(const char *name, bool is_dir, size_t size, void *ctx)
{
    inst_t *in = ctx;

    (void)size;

    if (is_dir || addon_wca_is_package_name(name))
    {
        return ESP_OK;
    }

    if (in->n_keep >= KEEP_MAX || strlen(name) >= ADDON_WCA_NAME_LEN)
    {
        in->keep_over = true;
        return ESP_OK;
    }

    memcpy(in->keep[in->n_keep++], name, strlen(name) + 1);
    return ESP_OK;
}

static bool copy_one(inst_t *in, const char *id, const char *name)
{
    char from[PATH_LEN];
    char to[PATH_LEN];
    size_t want = 0;
    size_t got = 0;
    filesystem_wstream_t *ws = NULL;

    snprintf(from, sizeof(from), ADDON_ROOT "/%s/%s", id, name);
    snprintf(to, sizeof(to), INST_DIR "/%s", name);

    FILE *f = filesystem_open(from, "rb");

    if (f == NULL)
    {
        return false;
    }

    bool ok = filesystem_size(from, &want) == ESP_OK &&
              filesystem_write_open(to, &ws) == ESP_OK;
    size_t n;

    while (ok && (n = filesystem_fread(in->buf, CHUNK, f)) > 0)
    {
        ok = filesystem_write_chunk(ws, in->buf, n) == ESP_OK;
        got += n;
    }

    filesystem_fclose(f);

    if (ok && got == want)
    {
        return filesystem_write_commit(ws) == ESP_OK;
    }

    if (ws != NULL)
    {
        filesystem_write_abort(ws);
    }

    return false;
}

/* an upgrade: what the device wrote goes into .inst (false: nothing moved) */
static bool keep_files(inst_t *in, const char *dir)
{
    in->n_keep = 0;
    in->keep_over = false;

    if (filesystem_list(dir, on_old, in) != ESP_OK || in->keep_over)
    {
        return false;
    }

    for (size_t i = 0; i < in->n_keep; i++)
    {
        if (!copy_one(in, in->id, in->keep[i]))
        {
            ESP_LOGW(TAG, "%s: %s could not be kept", in->id, in->keep[i]);
            return false;
        }
    }

    return true;
}

/* the old folder of an upgrade: /data/addons/.old_<id> */
static void old_path(char *out, size_t cap, const char *id)
{
    snprintf(out, cap, ADDON_ROOT "/" ADDON_OLD_PREFIX "%s", id);
}

typedef enum
{
    SWAP_OK = 0,
    SWAP_NONE,          /* nothing was changed                            */
    SWAP_BROKEN         /* the old folder could not be put back          */
} swap_t;

/* the old folder is renamed away, the new one put in its place (the
   folder lock is held) */
static swap_t swap(const char *dir, const char *id, bool upgrade)
{
    char old[OLD_LEN];

    if (!upgrade)
    {
        return (filesystem_rename(INST_DIR, dir) == ESP_OK) ? SWAP_OK
                                                            : SWAP_NONE;
    }

    old_path(old, sizeof(old), id);

    if (filesystem_exists(old))
    {
        addon_install_discard(old);
    }

    if (filesystem_rename(dir, old) != ESP_OK)
    {
        return SWAP_NONE;
    }

    if (filesystem_rename(INST_DIR, dir) != ESP_OK)
    {
        /* put the old one back; if that fails too, boot recovery does it
           (.old_<id> is still whole, with its manifest) */
        return (filesystem_rename(old, dir) == ESP_OK) ? SWAP_NONE
                                                       : SWAP_BROKEN;
    }

    addon_install_discard(old);

    if (filesystem_exists(old))
    {
        ESP_LOGW(TAG, "%s: the old files could not all be removed (they go "
                 "at the next boot)", dir);
    }

    return SWAP_OK;
}

/* does a settings section addon_<id> exist (stored, or a live add-on's)? */
static bool have_settings(const char *id)
{
    char name[ADDON_SETTINGS_NAME_LEN + 8];
    settings_stored_t st[2];

    snprintf(name, sizeof(name), "addon_%s", id);

    size_t n = settings_manager_stored_list(name, st, 2);

    for (size_t i = 0; i < n; i++)
    {
        if (strcmp(st[i].name, name) == 0)
        {
            return true;
        }
    }

    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        const addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) == 0 && s->state != ADDON_STATE_REMOVED &&
            addon_settings_name((uint8_t)i)[0] != '\0')
        {
            return true;
        }
    }

    return false;
}

/* ---- the request --------------------------------------------------------- */

static const char *status_text(int status)
{
    return (status == 413) ? "413 Payload Too Large"
           : (status == 411) ? "411 Length Required"
           : (status == 409) ? "409 Conflict"
           : (status == 500) ? "500 Internal Server Error" : "400 Bad Request";
}

/* read what is left of the body so the answer can reach the sender */
static void drain(httpd_req_t *req, inst_t *in, size_t left)
{
    while (left > 0)
    {
        int r = httpd_req_recv(req, (char *)in->buf,
                               (left < CHUNK) ? left : CHUNK);

        if (r <= 0)
        {
            return;
        }

        left -= (size_t)r;
    }
}

/* the body into .inst: NULL, or a refusal (status in in->status); a lost
   connection sets *gone */
static const char *receive(httpd_req_t *req, inst_t *in, bool *gone)
{
    size_t left = req->content_len;
    const char *bad = NULL;

    in->status = 400;

    while (left > 0 && bad == NULL)
    {
        int r = httpd_req_recv(req, (char *)in->buf,
                               (left < CHUNK) ? left : CHUNK);

        if (r <= 0)
        {
            *gone = true;
            return NULL;
        }

        left -= (size_t)r;
        bad = addon_wca_feed(&in->w, in->buf, (size_t)r, &OPS, in);
    }

    if (bad == NULL)
    {
        bad = addon_wca_finish(&in->w);
    }

    if (bad == NULL)
    {
        bad = addon_wca_main_check(&in->w, in->main);
    }

    if (bad != NULL)
    {
        drain(req, in, left);
    }

    return bad;
}

static esp_err_t refuse(httpd_req_t *req, inst_t *in, int status,
                        const char *sentence)
{
    clean(in);
    ESP_LOGW(TAG, "install refused: %s", sentence);
    return addon_send_error(req, status_text(status), sentence);
}

/* the folder lock, for the install: tries for 5 s (a kv.json write holds
   it for milliseconds, an add-on's start for up to 2.5 s of its code) */
static bool take_folder(void)
{
    for (int i = 0; i < 50; i++)
    {
        if (addon_folder_trylock())
        {
            return true;
        }

        vTaskDelay(pdMS_TO_TICKS(100));
    }

    return false;
}

/* with the folder lock held: the old folder's files kept, the swap made.
   NULL, or a refusal's sentence (status in in->status) */
static const char *place(inst_t *in, bool *upgrade)
{
    char dir[DIR_LEN];
    char path[PATH_LEN];

    in->status = 500;
    snprintf(dir, sizeof(dir), ADDON_ROOT "/%s", in->id);
    *upgrade = filesystem_exists(dir);

    /* 2026-12-29: an .old_<id> left by a failed put-back or discard: no new
       swap over it, whether <id> is there or not (a restart settles it) */
    snprintf(path, sizeof(path), ADDON_ROOT "/" ADDON_OLD_PREFIX "%s", in->id);

    if (filesystem_exists(path))
    {
        in->status = 409;
        snprintf(in->err, sizeof(in->err), ADDON_WCA_FMT_UNFINISHED, in->id);
        return in->err;
    }

    if (!*upgrade)
    {
        (void)filesystem_list(ADDON_ROOT, on_dir, in);

        if (in->n_dirs >= ADDON_MAX)
        {
            in->status = 409;
            snprintf(in->err, sizeof(in->err), ADDON_WCA_FMT_FULL, ADDON_MAX);
            return in->err;
        }
    }
    else
    {
        size_t len = 0;

        snprintf(path, sizeof(path), "%s/" ADDON_WCA_MANIFEST, dir);
        in->from[0] = '\0';

        if (filesystem_read(path, in->mtext, ADDON_MANIFEST_MAX, &len) ==
                ESP_OK &&
            addon_manifest_parse(in->mtext, len, &in->man, in->err,
                                 sizeof(in->err)) == ESP_OK)
        {
            snprintf(in->from, sizeof(in->from), "%s", in->man.version);
        }

        /* what runs wins over what the folder holds */
        (void)addon_slot_version(in->id, in->from, sizeof(in->from));

        if (!keep_files(in, dir))
        {
            return ADDON_WCA_ERR_KEEP;
        }
    }

    swap_t r = swap(dir, in->id, *upgrade);

    if (r == SWAP_OK && *upgrade)
    {
        /* 2026-12-29: marked under the folder lock, before a start can
           read the new files */
        addon_slot_replaced(in->id, in->version);
    }

    return (r == SWAP_OK) ? NULL
           : (r == SWAP_NONE) ? ADDON_WCA_ERR_SWAP : ADDON_WCA_ERR_PUTBACK;
}

/* the package is in .inst: put it in place and answer */
static esp_err_t put_in_place(httpd_req_t *req, inst_t *in)
{
    bool kept = have_settings(in->id);
    bool upgrade = false;

    /* 2026-12-29: the folder lock around the copy and the renames only,
       never over the body's receive */
    if (!take_folder())
    {
        return refuse(req, in, 409, ADDON_ERR_FILES_BUSY);
    }

    const char *bad = place(in, &upgrade);

    addon_folder_unlock();

    if (bad != NULL)
    {
        return refuse(req, in, in->status, bad);
    }

    char detail[SECURITY_LOG_DETAIL_LEN];
    char body[256];
    char who[40];

    (void)addon_wca_audit(detail, sizeof(detail), in->id, in->version,
                          upgrade);
    http_server_manager_peer_text(req, who, sizeof(who)); /* 2026-12-29 */
    security_log_event(SECURITY_LOG_ADDON_STATE, SECURITY_LOG_VIA_HTTP, who,
                       detail);
    ESP_LOGI(TAG, "%s %s installed (%s%s): starts after a restart", in->id,
             in->version, upgrade ? "upgrade from " : "new",
             upgrade ? in->from : "");

    if (addon_wca_answer(body, sizeof(body), in->id, in->version, in->name,
                         in->from, upgrade, kept) == 0)
    {
        return addon_send_error(req, "500 Internal Server Error",
                                "the add-on was installed: restart to start it");
    }

    httpd_resp_set_type(req, "application/json");
    return httpd_resp_send(req, body, HTTPD_RESP_USE_STRLEN);
}

/* 2026-12-29: the slot of an add-on whose folder an upgrade replaced: it
   keeps running its old VM, but is not started again on the new files */
void addon_slot_replaced(const char *id, const char *version)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        addon_slot_t *s = addon_slot((uint8_t)i);

        if (strcmp(s->dir, id) == 0 && s->state != ADDON_STATE_REMOVED)
        {
            addon_lock();
            snprintf(s->replaced, sizeof(s->replaced), "%s", version);
            addon_unlock();
        }
    }
}

bool addon_install_busy(void)
{
    return atomic_load(&s_busy);
}

static esp_err_t install(httpd_req_t *req)
{
    inst_t *in = heap_caps_calloc(1, sizeof(*in), MALLOC_CAP_SPIRAM);
    bool gone = false;

    if (in == NULL)
    {
        return addon_send_error(req, "500 Internal Server Error", "oom");
    }

    addon_wca_init(&in->w, addon_ui_max());
    clean(in);                                  /* what a failure left     */

    if (filesystem_mkdirs(INST_DIR) != ESP_OK)
    {
        heap_caps_free(in);
        return addon_send_error(req, "500 Internal Server Error",
                                ADDON_WCA_ERR_WRITE);
    }

    const char *bad = receive(req, in, &gone);
    esp_err_t err;

    if (gone)
    {
        ESP_LOGW(TAG, "install: the connection was lost");
        clean(in);
        err = ESP_FAIL;                         /* nobody to answer        */
    }
    else if (bad != NULL)
    {
        err = refuse(req, in, in->status, bad);
    }
    else
    {
        err = put_in_place(req, in);
    }

    clean(in);                                  /* nothing is left behind  */
    heap_caps_free(in);
    return err;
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

    if (atomic_exchange(&s_busy, true))
    {
        (void)addon_send_error(req, status_text(409), ADDON_WCA_ERR_BUSY);
        return ESP_FAIL;
    }

    esp_err_t err = install(req);

    atomic_store(&s_busy, false);
    return err;
}
