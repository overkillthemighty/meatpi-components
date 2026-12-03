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
 * @file autopid_dtc_db_files.c
 * @brief The stored DTC databases, read on demand (2026-12-03): nothing of
 *        a database stays in RAM. Every call lists the two folders
 *        (/data/autopid/dtc_db in flash, /sd/autopid/dtc_db on the card
 *        when one is mounted) and reads the files it needs, in name
 *        order. The file reads run in a flash job (flash_jobs_run): the
 *        caller may be a task on a PSRAM stack (HTTP server, script
 *        engine), which must not touch the flash. One mutex keeps a
 *        store or a delete from replacing a file while a call reads it
 *        (FAT refuses to replace an open file).
 */
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"

#include "cJSON.h"
#include "filesystem.h"
#include "flash_jobs.h"

#include "autopid.h"
#include "autopid_private.h"

static const char *TAG = "autopid";

#define DIR_FLASH "/data/autopid/dtc_db"
#define DIR_SD    "/sd/autopid/dtc_db"
#define SEARCH_BUF 4096

static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;   /* internal: FreeRTOS object */

void ap_dtc_db_init(void)
{
    if (s_lock == NULL)
    {
        s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    }
}

void ap_dtc_dbf_lock(void)
{
    ap_dtc_db_init();
    xSemaphoreTake(s_lock, portMAX_DELAY);
}

void ap_dtc_dbf_unlock(void)
{
    xSemaphoreGive(s_lock);
}

bool ap_dtc_dbf_name_ok(const char *name)
{
    size_t n = (name != NULL) ? strlen(name) : 0;

    if (n == 0 || n >= AP_DTC_DB_NAME_LEN)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        if (!isalnum((unsigned char)c) && c != '_' && c != '-')
        {
            return false;
        }
    }

    return true;
}

void ap_dtc_dbf_path(char *buf, size_t cap, const char *name, bool sd)
{
    snprintf(buf, cap, "%s/%s.db", sd ? DIR_SD : DIR_FLASH, name);
}

/* ---- the folders ------------------------------------------------------------------ */

static void set_add(ap_dbf_set_t *set, const char *base, bool sd,
                    size_t size)
{
    int pos = 0;

    /* by name, the flash copy first when both places hold one */
    while (pos < set->n)
    {
        int c = strcmp(set->f[pos].name, base);

        if (c > 0 || (c == 0 && set->f[pos].sd && !sd))
        {
            break;
        }

        pos++;
    }

    if (pos >= AP_DTC_DB_MAX)
    {
        return;                     /* the highest names fall off       */
    }

    int last = (set->n < AP_DTC_DB_MAX) ? set->n : AP_DTC_DB_MAX - 1;

    for (int i = last; i > pos; i--)
    {
        set->f[i] = set->f[i - 1];
    }

    ap_dbf_t *e = &set->f[pos];

    snprintf(e->name, sizeof(e->name), "%s", base);
    e->sd = sd;
    e->size = size;
    e->entries = -1;

    if (set->n < AP_DTC_DB_MAX)
    {
        set->n++;
    }
}

typedef struct
{
    ap_dbf_set_t *set;
    bool          sd;
} enum_ctx_t;

static esp_err_t enum_cb(const char *name, bool is_dir, size_t size,
                         void *arg)
{
    enum_ctx_t *c = arg;
    size_t n = strlen(name);

    if (!is_dir && n > 3 && strcmp(name + n - 3, ".db") == 0 &&
        n - 3 < AP_DTC_DB_NAME_LEN)
    {
        char base[AP_DTC_DB_NAME_LEN];

        memcpy(base, name, n - 3);
        base[n - 3] = '\0';

        if (ap_dtc_dbf_name_ok(base))
        {
            set_add(c->set, base, c->sd, size);
        }
    }

    return ESP_OK;
}

void ap_dtc_dbf_enum(ap_dbf_set_t *set)
{
    enum_ctx_t c = { set, false };

    set->n = 0;
    (void)filesystem_list(DIR_FLASH, enum_cb, &c);

    c.sd = true;
    set->sd_up = (filesystem_list(DIR_SD, enum_cb, &c) !=
                  ESP_ERR_INVALID_STATE);
}

/* ---- reading one file (in a job: internal stack) --------------------------------------- */

static int read_at(void *ctx, uint32_t off, char *buf, size_t len)
{
    FILE *f = ctx;

    if (fseek(f, (long)off, SEEK_SET) != 0)
    {
        return -1;
    }

    return (int)fread(buf, 1, len, f);
}

static FILE *open_db(const ap_dbf_t *e)
{
    char path[64];

    ap_dtc_dbf_path(path, sizeof(path), e->name, e->sd);

    FILE *f = filesystem_open(path, "rb");

    if (f != NULL)
    {
        setvbuf(f, NULL, _IONBF, 0);   /* bisecting: read what is asked */
    }

    return f;
}

/** The entry count of the header "#dtcdb1 <n>\n", -1 when it is not one. */
static int header_entries(FILE *f)
{
    char b[32];
    int got = read_at(f, 0, b, sizeof(b) - 1);

    if (got < 9 || memcmp(b, "#dtcdb1 ", 8) != 0)
    {
        return -1;
    }

    b[got] = '\0';
    return atoi(b + 8);
}

static esp_err_t headers_job(void *arg)
{
    ap_dbf_set_t *set = arg;

    for (int i = 0; i < set->n; i++)
    {
        FILE *f = open_db(&set->f[i]);

        if (f != NULL)
        {
            set->f[i].entries = header_entries(f);
            (void)filesystem_fclose(f);
        }
    }

    return ESP_OK;
}

void ap_dtc_dbf_headers(ap_dbf_set_t *set)
{
    (void)flash_jobs_run(headers_job, set);
}

bool ap_dtc_dbf_check(const char *name, bool sd, int entries)
{
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    bool ok = false;

    if (set != NULL)
    {
        set->n = 1;
        snprintf(set->f[0].name, sizeof(set->f[0].name), "%s", name);
        set->f[0].sd = sd;
        set->f[0].entries = -1;
        ap_dtc_dbf_headers(set);
        ok = (set->f[0].entries == entries);
        heap_caps_free(set);
    }

    return ok;
}

/* ---- lookup: one job, every file once ---------------------------------------------------- */

typedef struct
{
    ap_dbf_set_t     set;
    const char *const *codes;
    int              n;
    ap_dtc_dbf_hit_t hit;
    void            *hit_ctx;
    bool             done[AP_DTC_DBF_QUERY_MAX];
} lookup_job_t;

static bool base_code(const char *code, char base[6])
{
    size_t n = (code != NULL) ? strlen(code) : 0;

    /* a database keys on the 5 characters: "P2463-1F" is "P2463" */
    if (n < 5 || (n > 5 && code[5] != '-'))
    {
        return false;
    }

    memcpy(base, code, 5);
    base[5] = '\0';
    return true;
}

static esp_err_t lookup_job(void *arg)
{
    lookup_job_t *j = arg;
    int left = j->n;
    char desc[AP_DTC_DESC_MAX + 1];
    char base[6];

    ap_dtc_dbf_enum(&j->set);

    for (int d = 0; d < j->set.n && left > 0; d++)
    {
        FILE *f = open_db(&j->set.f[d]);

        if (f == NULL)
        {
            continue;
        }

        for (int i = 0; i < j->n; i++)
        {
            if (!j->done[i] && base_code(j->codes[i], base) &&
                ap_dtc_db_find(read_at, f, j->set.f[d].size, base, desc,
                               sizeof(desc)))
            {
                j->done[i] = true;
                left--;
                j->hit(j->hit_ctx, i, desc);
            }
        }

        (void)filesystem_fclose(f);
    }

    return ESP_OK;
}

void ap_dtc_dbf_lookup(const char *const *codes, int n,
                       ap_dtc_dbf_hit_t hit, void *ctx)
{
    if (codes == NULL || n <= 0 || hit == NULL)
    {
        return;
    }

    lookup_job_t *j = heap_caps_calloc(1, sizeof(*j), MALLOC_CAP_SPIRAM);

    if (j == NULL)
    {
        return;
    }

    j->codes = codes;
    j->n = (n > AP_DTC_DBF_QUERY_MAX) ? AP_DTC_DBF_QUERY_MAX : n;
    j->hit = hit;
    j->hit_ctx = ctx;

    ap_dtc_dbf_lock();
    (void)flash_jobs_run(lookup_job, j);
    ap_dtc_dbf_unlock();
    heap_caps_free(j);
}

/* ---- search: one job a file, streamed ------------------------------------------------------ */

typedef struct
{
    const ap_dbf_t *e;
    const char     *q;
    int             offset;
    int             limit;
    int             total;
    int             emitted;
    cJSON          *arr;
    char           *buf;
} search_job_t;

static void search_line(search_job_t *s, const char *line, size_t len)
{
    if (len < 6 || line[5] != '\t' || len > 5 + 1 + AP_DTC_DESC_MAX)
    {
        return;                     /* the header, or not a line        */
    }

    char code[6];
    char desc[AP_DTC_DESC_MAX + 1];
    size_t dl = len - 6;

    memcpy(code, line, 5);
    code[5] = '\0';
    memcpy(desc, line + 6, dl);
    desc[dl] = '\0';

    if (!ap_dtc_db_match(code, desc, dl, s->q))
    {
        return;
    }

    if (s->total >= s->offset && s->emitted < s->limit)
    {
        cJSON *o = cJSON_CreateObject();

        cJSON_AddStringToObject(o, "code", code);
        cJSON_AddStringToObject(o, "desc", desc);
        cJSON_AddStringToObject(o, "db", s->e->name);
        cJSON_AddItemToArray(s->arr, o);
        s->emitted++;
    }

    s->total++;
}

static esp_err_t search_job(void *arg)
{
    search_job_t *s = arg;
    FILE *f = open_db(s->e);
    size_t keep = 0;

    if (f == NULL)
    {
        return ESP_OK;
    }

    while (true)
    {
        size_t got = fread(s->buf + keep, 1, SEARCH_BUF - keep, f);
        size_t end = keep + got;
        size_t pos = 0;

        for (size_t i = 0; i < end; i++)
        {
            if (s->buf[i] == '\n')
            {
                search_line(s, s->buf + pos, i - pos);
                pos = i + 1;
            }
        }

        if (got == 0)
        {
            search_line(s, s->buf + pos, end - pos);   /* no last \n */
            break;
        }

        keep = end - pos;
        memmove(s->buf, s->buf + pos, keep);

        if (keep == SEARCH_BUF)
        {
            keep = 0;               /* a line no valid file holds       */
        }
    }

    (void)filesystem_fclose(f);
    return ESP_OK;
}

cJSON *ap_dtc_db_search_json(const char *q, const char *db_name,
                             int offset, int limit)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "items");
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    /* PSRAM: the flash driver copies through its own internal bounce
     * buffer, and internal RAM is the scarce heap on this unit */
    char *buf = heap_caps_malloc(SEARCH_BUF, MALLOC_CAP_SPIRAM);
    search_job_t s = { .q = q, .offset = offset, .limit = limit,
                       .arr = arr };

    s.buf = buf;

    if (set != NULL && buf != NULL && arr != NULL)
    {
        ap_dtc_dbf_lock();
        ap_dtc_dbf_enum(set);

        for (int i = 0; i < set->n; i++)
        {
            if (db_name != NULL && db_name[0] != '\0' &&
                strcmp(set->f[i].name, db_name) != 0)
            {
                continue;
            }

            s.e = &set->f[i];
            (void)flash_jobs_run(search_job, &s);
        }

        ap_dtc_dbf_unlock();
    }

    heap_caps_free(set);
    heap_caps_free(buf);
    cJSON_AddNumberToObject(o, "total", s.total);
    return o;
}

/* ---- list + boot ------------------------------------------------------------ */

cJSON *ap_dtc_db_list_json(void)
{
    cJSON *o = cJSON_CreateObject();
    cJSON *arr = cJSON_AddArrayToObject(o, "dbs");
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);
    bool sd = false;

    if (set != NULL)
    {
        ap_dtc_dbf_lock();
        ap_dtc_dbf_enum(set);
        ap_dtc_dbf_headers(set);
        ap_dtc_dbf_unlock();
        sd = set->sd_up;

        for (int i = 0; i < set->n && arr != NULL; i++)
        {
            cJSON *e = cJSON_CreateObject();

            cJSON_AddStringToObject(e, "name", set->f[i].name);
            cJSON_AddNumberToObject(e, "entries", set->f[i].entries);
            cJSON_AddNumberToObject(e, "bytes", (double)set->f[i].size);
            cJSON_AddStringToObject(e, "where",
                                    set->f[i].sd ? "sd" : "flash");
            cJSON_AddItemToArray(arr, e);
        }

        heap_caps_free(set);
    }

    cJSON_AddNumberToObject(o, "max", AP_DTC_DB_MAX);
    cJSON_AddBoolToObject(o, "sd", sd);
    return o;
}

void ap_dtc_db_load_all(void)
{
    /* nothing is loaded: a database is read where it is needed. The
       boot only says which ones are stored (the card may mount later) */
    ap_dbf_set_t *set = heap_caps_calloc(1, sizeof(*set),
                                         MALLOC_CAP_SPIRAM);

    if (set == NULL)
    {
        return;
    }

    ap_dtc_dbf_lock();
    ap_dtc_dbf_enum(set);
    ap_dtc_dbf_headers(set);
    ap_dtc_dbf_unlock();

    for (int i = 0; i < set->n; i++)
    {
        ESP_LOGI(TAG, "dtc db '%s': %d entries, %s", set->f[i].name,
                 set->f[i].entries, set->f[i].sd ? "sd" : "flash");
    }

    heap_caps_free(set);
}
