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
 * @file addon_update_http.c
 * @brief The routes (addon_update/HTTP_API.md, 2026-12-30): GET
 *        /api/addon_update, POST /api/addon_update/check, and (phase 3) POST
 *        /api/addon_update/install and /abort. Own-routes pattern; errors
 *        carry a snake_case `code` beside the house `error` sentence (the
 *        sentences are pure, addon_update_install_core.c).
 */
#include "addon_update_private.h"

#include <stdlib.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_http_server.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"
#include "http_server_manager.h"

static esp_err_t send_json(httpd_req_t *req, cJSON *o, const char *status)
{
    char *js = cJSON_PrintUnformatted(o);

    cJSON_Delete(o);

    if (js == NULL)
    {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR,
                                   "serialize");
    }

    httpd_resp_set_type(req, "application/json");
    httpd_resp_set_status(req, status);
    httpd_resp_send(req, js, strlen(js));
    free(js);
    return ESP_OK;
}

static cJSON *error_json(const char *code, const char *text)
{
    cJSON *o = cJSON_CreateObject();

    if (o != NULL)
    {
        cJSON_AddStringToObject(o, "error", text);
        cJSON_AddStringToObject(o, "code", code);
    }

    return o;
}

/** An error with its own sentence (a bad field names itself). */
static esp_err_t send_error_text(httpd_req_t *req, const char *status, const char *code,
                                 const char *text)
{
    cJSON *o = error_json(code, text);

    if (o == NULL)
    {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "mem");
    }

    return send_json(req, o, status);
}

static const char *status_line(int http)
{
    switch (http)
    {
        case 400: return "400 Bad Request";
        case 404: return "404 Not Found";
        default:  return "409 Conflict";
    }
}

static esp_err_t send_error(httpd_req_t *req, const char *status, const char *code)
{
    return send_error_text(req, status, code, adu_code_text(code));
}

/* ---- GET /api/addon_update ----------------------------------------------------- */

static cJSON *names_array(const char *csv)
{
    cJSON *arr = cJSON_CreateArray();
    char tmp[ADDON_UPDATE_PERMS_LEN];
    char *save = NULL;

    snprintf(tmp, sizeof(tmp), "%s", csv);

    for (char *t = strtok_r(tmp, ",", &save); t != NULL;
         t = strtok_r(NULL, ",", &save))
    {
        cJSON_AddItemToArray(arr, cJSON_CreateString(t));
    }

    return arr;
}

static cJSON *latest_json(const addon_update_item_t *it)
{
    cJSON *l = cJSON_CreateObject();
    cJSON *res;

    cJSON_AddStringToObject(l, "version", it->latest_version);
    cJSON_AddStringToObject(l, "date", it->latest_date);
    cJSON_AddStringToObject(l, "summary", it->latest_summary);
    cJSON_AddNumberToObject(l, "size", it->latest_size);
    cJSON_AddStringToObject(l, "notes_url", it->latest_notes_url);
    cJSON_AddStringToObject(l, "min_fw", it->latest_min_fw);
    cJSON_AddItemToObject(l, "permissions", names_array(it->latest_permissions));
    res = cJSON_AddObjectToObject(l, "resources");
    cJSON_AddNumberToObject(res, "psram_kb", it->latest_psram_kb);
    cJSON_AddNumberToObject(res, "sd_kb", it->latest_sd_kb);
    cJSON_AddStringToObject(res, "cpu", it->latest_cpu);
    return l;
}

static cJSON *item_json(const addon_update_item_t *it)
{
    cJSON *o = cJSON_CreateObject();

    cJSON_AddStringToObject(o, "id", it->id);
    cJSON_AddStringToObject(o, "name", it->name);
    cJSON_AddStringToObject(o, "state", it->state);
    cJSON_AddStringToObject(o, "installed", it->installed);
    cJSON_AddStringToObject(o, "pending", it->pending);
    cJSON_AddBoolToObject(o, "known", it->known);
    cJSON_AddBoolToObject(o, "installed_yanked", it->installed_yanked);
    cJSON_AddStringToObject(o, "yank_reason", it->yank_reason);

    if (it->have_latest)
    {
        cJSON_AddItemToObject(o, "latest", latest_json(it));
    }
    else
    {
        cJSON_AddNullToObject(o, "latest");
    }

    cJSON_AddBoolToObject(o, "available", it->available);
    cJSON_AddBoolToObject(o, "installable", it->installable);
    cJSON_AddStringToObject(o, "reason", it->reason);
    cJSON_AddStringToObject(o, "needs_fw", it->needs_fw);
    cJSON_AddItemToObject(o, "added_permissions", names_array(it->added_permissions));

    if (it->last_result.valid)
    {
        const addon_update_result_t *r = &it->last_result;
        cJSON *l = cJSON_AddObjectToObject(o, "last_result");

        cJSON_AddStringToObject(l, "from", r->from);
        cJSON_AddStringToObject(l, "to", r->to);
        cJSON_AddStringToObject(l, "state", adu_job_state_str(r->state));
        cJSON_AddStringToObject(l, "error", r->error);
        cJSON_AddStringToObject(l, "detail", r->detail);
        cJSON_AddNumberToObject(l, "time", (double)r->time);
    }
    else
    {
        cJSON_AddNullToObject(o, "last_result");
    }

    return o;
}

static void check_json(cJSON *o, const addon_update_status_t *s)
{
    if (s->checked)
    {
        cJSON *k = cJSON_AddObjectToObject(o, "last_check");

        cJSON_AddNumberToObject(k, "time", (double)s->check_time);
        cJSON_AddBoolToObject(k, "ok", s->check_ok);
        cJSON_AddStringToObject(k, "error", s->check_error);
        cJSON_AddBoolToObject(k, "etag_hit", s->etag_hit);
        cJSON_AddNumberToObject(k, "age_s", s->check_age_s);
        cJSON_AddNumberToObject(k, "next_in_s", s->next_in_s);
        cJSON_AddNumberToObject(k, "count", s->checks);
    }
    else
    {
        cJSON_AddNullToObject(o, "last_check");
        cJSON_AddNumberToObject(o, "next_in_s", s->next_in_s);
    }
}

static void job_json(cJSON *o, const addon_update_status_t *s)
{
    if (s->job_active || s->job_state != ADDON_UPDATE_JOB_IDLE)
    {
        cJSON *j = cJSON_AddObjectToObject(o, "job");

        cJSON_AddNumberToObject(j, "id", s->job_id);
        cJSON_AddBoolToObject(j, "active", s->job_active);
        cJSON_AddStringToObject(j, "addon", s->job_addon);
        cJSON_AddStringToObject(j, "version", s->job_version);
        cJSON_AddStringToObject(j, "from", s->job_from);
        cJSON_AddStringToObject(j, "state", adu_job_state_str(s->job_state));
        cJSON_AddNumberToObject(j, "received", s->job_received);
        cJSON_AddNumberToObject(j, "total", s->job_total);
        cJSON_AddNumberToObject(j, "pct",
                                (s->job_total > 0)
                                    ? (double)(100ULL * s->job_received / s->job_total)
                                    : 0);
        cJSON_AddNumberToObject(j, "attempt", s->job_attempt);
        cJSON_AddStringToObject(j, "error", s->job_error);
        cJSON_AddStringToObject(j, "detail", s->job_detail);
        cJSON_AddBoolToObject(j, "restart", s->job_restart);
        cJSON_AddBoolToObject(j, "restart_needed", s->job_restart_needed);
    }
    else
    {
        cJSON_AddNullToObject(o, "job");
    }
}

static cJSON *status_json(const addon_update_status_t *s)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr;

    if (o == NULL)
    {
        return NULL;
    }

    cJSON_AddBoolToObject(o, "enabled", s->enabled);
    cJSON_AddStringToObject(o, "channel", s->channel);
    cJSON_AddStringToObject(o, "channel_from", s->channel_from);

    cJSON *l = cJSON_AddObjectToObject(o, "list");

    cJSON_AddStringToObject(l, "url", s->list_url);
    cJSON_AddStringToObject(l, "state", s->list_state);
    cJSON_AddNumberToObject(l, "dropped", s->list_dropped);
    cJSON_AddNumberToObject(l, "addons", s->list_addons);

    cJSON *c = cJSON_AddObjectToObject(o, "cellular");

    cJSON_AddStringToObject(c, "policy", s->cellular_policy);
    cJSON_AddStringToObject(c, "uplink", s->uplink);
    cJSON_AddBoolToObject(c, "is_cellular", s->is_cellular);
    cJSON_AddBoolToObject(o, "busy_firmware", s->busy_firmware);
    check_json(o, s);
    cJSON_AddNumberToObject(o, "updates_available", s->updates_available);
    arr = cJSON_AddArrayToObject(o, "installed");

    for (size_t i = 0; i < s->n_installed; i++)
    {
        cJSON_AddItemToArray(arr, item_json(&s->installed[i]));
    }

    job_json(o, s);
    return o;
}

static esp_err_t get_handler(httpd_req_t *req)
{
    static addon_update_status_t st EXT_RAM_BSS_ATTR; /* 10 KB: never a stack frame */
    static SemaphoreHandle_t lock;
    static StaticSemaphore_t lock_buf;

    if (lock == NULL)
    {
        lock = xSemaphoreCreateMutexStatic(&lock_buf);
    }

    xSemaphoreTake(lock, portMAX_DELAY);

    esp_err_t err = addon_update_status(&st);
    cJSON *o = (err == ESP_OK) ? status_json(&st) : NULL;

    xSemaphoreGive(lock);

    if (o == NULL)
    {
        return send_error(req, "503 Service Unavailable", "busy");
    }

    return send_json(req, o, "200 OK");
}

/* ---- POST /api/addon_update/check --------------------------------------------------- */

#define ADU_BODY_MAX 256

/** The body is optional and ignored, but when there is one it must be an
 *  object (`{}`): the same rule as the other POST routes. */
static bool body_ok(httpd_req_t *req)
{
    char buf[ADU_BODY_MAX + 1];
    size_t got = 0;
    bool ok;

    if (req->content_len == 0)
    {
        return true;
    }

    if (req->content_len > ADU_BODY_MAX)
    {
        return false;
    }

    while (got < req->content_len)
    {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);

        if (r <= 0)
        {
            return false;
        }

        got += (size_t)r;
    }

    buf[got] = '\0';

    cJSON *body = cJSON_Parse(buf);

    ok = cJSON_IsObject(body);
    cJSON_Delete(body);
    return ok;
}

static esp_err_t check_handler(httpd_req_t *req)
{
    uint32_t id = 0;
    char why[ADDON_UPDATE_CODE_LEN] = "";

    if (!body_ok(req))
    {
        return send_error(req, "400 Bad Request", "bad_request");
    }

    esp_err_t err = addon_update_check_now(&id, why);

    if (err == ESP_ERR_INVALID_STATE || err == ESP_ERR_NOT_ALLOWED)
    {
        return send_error(req, "409 Conflict", why[0] ? why : "busy");
    }

    if (err != ESP_OK)
    {
        return send_error(req, "500 Internal Server Error", esp_err_to_name(err));
    }

    cJSON *o = cJSON_CreateObject();

    cJSON_AddNumberToObject(o, "job_id", id);
    cJSON_AddStringToObject(o, "state", "checking");
    return send_json(req, o, "202 Accepted");
}

/* ---- POST /api/addon_update/install and /abort ---------------------------------------- */

#define ADU_INSTALL_BODY_MAX 1024

/** The request body into @p buf (NUL-terminated); false when it is not there
 *  or too big. */
static bool read_body(httpd_req_t *req, char *buf, size_t cap)
{
    size_t got = 0;

    if (req->content_len == 0 || req->content_len >= cap)
    {
        return false;
    }

    while (got < req->content_len)
    {
        int r = httpd_req_recv(req, buf + got, req->content_len - got);

        if (r <= 0)
        {
            return false;
        }

        got += (size_t)r;
    }

    buf[got] = '\0';
    return true;
}

/** `confirm_permissions` into @p csv: an array of at most 12 names. */
static bool confirm_csv(const cJSON *arr, char *csv, size_t cap)
{
    size_t used = 0;

    csv[0] = '\0';

    if (arr == NULL || cJSON_IsNull(arr))
    {
        return true;
    }

    if (!cJSON_IsArray(arr) || (unsigned)cJSON_GetArraySize(arr) > ADU_CONFIRM_MAX_NAMES)
    {
        return false;
    }

    const cJSON *n;

    cJSON_ArrayForEach(n, arr)
    {
        if (!cJSON_IsString(n) || !adu_confirm_name_ok(n->valuestring) ||
            used + strlen(n->valuestring) + 2 > cap)
        {
            return false;
        }

        used += (size_t)snprintf(csv + used, cap - used, "%s%s", used ? "," : "",
                                 n->valuestring);
    }

    return true;
}

/** An optional boolean: absent or null is false. */
static bool opt_bool(const cJSON *root, const char *key, bool *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(root, key);

    *out = false;

    if (v == NULL || cJSON_IsNull(v))
    {
        return true;
    }

    *out = cJSON_IsTrue(v);
    return cJSON_IsBool(v);
}

static esp_err_t refusal_response(httpd_req_t *req, const char *code,
                                  const addon_update_install_t *r)
{
    cJSON *o = error_json(code, adu_code_text(code));

    if (o == NULL)
    {
        return httpd_resp_send_err(req, HTTPD_500_INTERNAL_SERVER_ERROR, "mem");
    }

    if (strcmp(code, "needs_confirm_permissions") == 0)
    {
        cJSON_AddItemToObject(o, "added", names_array(r->added));
    }
    else if (strcmp(code, "needs_firmware") == 0 && r->needs_fw[0] != '\0')
    {
        cJSON_AddStringToObject(o, "needs_fw", r->needs_fw);
    }

    return send_json(req, o, status_line(adu_code_status(code)));
}

static esp_err_t install_handler(httpd_req_t *req)
{
    char body[ADU_INSTALL_BODY_MAX];
    char csv[ADU_CONFIRM_LEN];
    char why[ADDON_UPDATE_CODE_LEN];
    addon_update_install_t r;
    bool restart = false;
    bool downgrade = false;

    if (!read_body(req, body, sizeof(body)))
    {
        return send_error_text(req, status_line(400), "bad_request",
                               adu_arg_text(ADU_ARG_BODY));
    }

    cJSON *root = cJSON_Parse(body);
    const cJSON *id = cJSON_GetObjectItemCaseSensitive(root, "id");
    const cJSON *ver = cJSON_GetObjectItemCaseSensitive(root, "version");
    const char *bad = NULL;
    adu_version_t v;

    if (!cJSON_IsObject(root))
    {
        bad = adu_arg_text(ADU_ARG_BODY);
    }
    else if (!cJSON_IsString(id) || !adu_id_valid(id->valuestring))
    {
        bad = adu_arg_text(ADU_ARG_ID);
    }
    else if (ver != NULL && !cJSON_IsNull(ver) &&
             !(cJSON_IsString(ver) && adu_version_parse(ver->valuestring, &v)))
    {
        bad = adu_arg_text(ADU_ARG_VERSION);
    }
    else if (!confirm_csv(cJSON_GetObjectItemCaseSensitive(root, "confirm_permissions"),
                          csv, sizeof(csv)))
    {
        bad = adu_arg_text(ADU_ARG_CONFIRM);
    }
    else if (!opt_bool(root, "restart", &restart))
    {
        bad = adu_arg_text(ADU_ARG_RESTART);
    }
    else if (!opt_bool(root, "allow_downgrade", &downgrade))
    {
        bad = adu_arg_text(ADU_ARG_DOWNGRADE);
    }

    if (bad != NULL)
    {
        cJSON_Delete(root);
        return send_error_text(req, status_line(400), "bad_request", bad);
    }

    uint32_t flags = (restart ? ADDON_UPDATE_FLAG_RESTART : 0U) |
                     (downgrade ? ADDON_UPDATE_FLAG_DOWNGRADE : 0U);
    esp_err_t err = addon_update_install(
        id->valuestring, cJSON_IsString(ver) ? ver->valuestring : NULL, csv, flags, &r, why);

    cJSON_Delete(root);

    if (err == ESP_ERR_NOT_ALLOWED)
    {
        return refusal_response(req, why, &r);
    }

    if (err != ESP_OK)
    {
        return send_error(req, "500 Internal Server Error", esp_err_to_name(err));
    }

    cJSON *o = cJSON_CreateObject();

    if (r.already)
    {
        cJSON_AddBoolToObject(o, "already", true);
        cJSON_AddStringToObject(o, "addon", r.addon);
        cJSON_AddStringToObject(o, "version", r.version);
        return send_json(req, o, "200 OK");
    }

    cJSON_AddNumberToObject(o, "job_id", r.job_id);
    cJSON_AddStringToObject(o, "state", adu_job_state_str(r.state));
    cJSON_AddStringToObject(o, "addon", r.addon);
    cJSON_AddStringToObject(o, "version", r.version);
    cJSON_AddStringToObject(o, "from", r.from);
    return send_json(req, o, "202 Accepted");
}

static esp_err_t abort_handler(httpd_req_t *req)
{
    char why[ADDON_UPDATE_CODE_LEN];
    uint32_t id = 0;

    if (!body_ok(req))
    {
        return send_error_text(req, status_line(400), "bad_request",
                               adu_arg_text(ADU_ARG_BODY));
    }

    if (addon_update_abort(&id, why) != ESP_OK)
    {
        return send_error(req, status_line(409), why);
    }

    cJSON *o = cJSON_CreateObject();

    cJSON_AddBoolToObject(o, "aborted", true);
    cJSON_AddNumberToObject(o, "job_id", id);
    return send_json(req, o, "200 OK");
}

esp_err_t adu_register_http(void)
{
    static const httpd_uri_t URIS[] =
    {
        { .uri = "/api/addon_update", .method = HTTP_GET, .handler = get_handler },
        { .uri = "/api/addon_update/check", .method = HTTP_POST,
          .handler = check_handler },
        { .uri = "/api/addon_update/install", .method = HTTP_POST,
          .handler = install_handler },
        { .uri = "/api/addon_update/abort", .method = HTTP_POST,
          .handler = abort_handler },
    };

    return http_server_manager_register_handlers(URIS,
                                                 sizeof(URIS) / sizeof(URIS[0]));
}
