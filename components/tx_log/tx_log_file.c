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
 * @file tx_log_file.c
 * @brief The transmit log's SD writer (2026-12-07, private build): a
 *        low-priority task appends the ring's new lines to
 *        /sd/txlog/tx_<boot>_<part>.csv every 10 s, at 8 KB pending, or on
 *        tx_log_flush(). Each flush is open -> write -> fflush+fsync ->
 *        close (the log_sinks file sink's pattern: no handle is held, a card
 *        yank costs nothing, the file is always downloadable). One file per
 *        boot, a new part at 768 KB, the oldest files pruned past 60 (45 MB
 *        at most). Card absent: the ring keeps the lines, one W line.
 */
#include <dirent.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_heap_caps.h"
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "external_storage.h"

#include "tx_log.h"
#include "tx_log_core.h"
#include "tx_log_private.h"

#define TXL_DIR        "/sd/txlog"
#define TXL_FLUSH_MS   10000u
#define TXL_HIWATER    8192u
#define TXL_FILE_CAP   (768u * 1024u)
#define TXL_KEEP_FILES 60
#define TXL_CHUNK      1024u
#define TXL_STACK      6144 /* internal: FATFS writes (the log_sinks size) */

static const char *TAG = "tx_log";

static TaskHandle_t s_task;
static SemaphoreHandle_t s_done;
static StaticSemaphore_t s_done_buf; /* internal: FreeRTOS object */
static volatile bool s_req;
static uint8_t *s_drain;      /* TXL_CHUNK, internal DMA-capable heap */
static uint64_t s_cursor;     /* the ring offset the card has */
static uint32_t s_boot_id;
static uint32_t s_part;
static uint32_t s_written;
static uint32_t s_errors;
static bool s_warned;

static void path_for(char *out, size_t cap, uint32_t boot, uint32_t part)
{
    char name[32];

    txl_file_name(name, sizeof(name), boot, part);
    snprintf(out, cap, TXL_DIR "/%s", name);
}

/** Delete the oldest files past TXL_KEEP_FILES. */
static void prune(void)
{
    uint32_t keys[TXL_KEEP_FILES * 2];
    int n = 0;
    DIR *dir = opendir(TXL_DIR);

    if (dir == NULL)
    {
        return;
    }

    struct dirent *e;

    while ((e = readdir(dir)) != NULL && n < (int)(sizeof(keys) / sizeof(keys[0])))
    {
        if (txl_file_key(e->d_name, &keys[n]))
        {
            n++;
        }
    }

    closedir(dir);

    int victims = txl_prune_victims(keys, n, TXL_KEEP_FILES);

    for (int i = 0; i < victims; i++)
    {
        char path[64];

        path_for(path, sizeof(path), keys[i] / 100u, keys[i] % 100u);
        unlink(path);
    }
}

/** Open this boot's current part for append; its size in *size. A part that
 *  starts empty is the moment to prune (the new file counts). */
static FILE *open_part(uint32_t *size)
{
    char path[64];
    struct stat st;

    mkdir(TXL_DIR, 0775);
    path_for(path, sizeof(path), s_boot_id, s_part);
    *size = (stat(path, &st) == 0) ? (uint32_t)st.st_size : 0u;

    FILE *f = fopen(path, "a");

    if (f != NULL && *size == 0)
    {
        prune();
    }

    return f;
}

/** Append everything new to the card. */
static void flush_ring(void)
{
    FILE *f = NULL;
    uint32_t fsize = 0;

    for (;;)
    {
        uint64_t next = s_cursor;
        size_t n = txl_priv_read(&next, (char *)s_drain, TXL_CHUNK);

        if (n == 0)
        {
            break;
        }

        if (f != NULL && txl_rotate_needed(fsize, (uint32_t)n, TXL_FILE_CAP) &&
            s_part < 99)
        {
            fclose(f);
            f = NULL;
            s_part++;
        }

        if (f == NULL)
        {
            f = open_part(&fsize);

            if (f == NULL)
            {
                s_errors++;
                return; /* card gone: the ring keeps the rest */
            }

            if (txl_rotate_needed(fsize, (uint32_t)n, TXL_FILE_CAP) &&
                s_part < 99)
            {
                fclose(f); /* this boot's file is full: the next part */
                f = NULL;
                s_part++;
                continue;
            }
        }

        if (fwrite(s_drain, 1, n, f) != n)
        {
            s_errors++;
            break;
        }

        fsize += (uint32_t)n;
        s_written += (uint32_t)n;
        s_cursor = next;
    }

    if (f != NULL)
    {
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
}

static void writer_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();

    (void)arg;

    for (;;)
    {
        ulTaskNotifyTake(pdTRUE, pdMS_TO_TICKS(1000));

        bool req = s_req;

        s_req = false;
        txl_priv_housekeeping(req);

        uint64_t pending = txl_priv_pending(s_cursor);
        TickType_t now = xTaskGetTickCount();
        bool due = req || pending >= TXL_HIWATER ||
                   (pending > 0 &&
                    (now - last) >= pdMS_TO_TICKS(TXL_FLUSH_MS));

        if (due && !external_storage_is_mounted())
        {
            if (!s_warned)
            {
                s_warned = true;
                ESP_LOGW(TAG, "no SD card: the transmit log stays in RAM");
            }

            due = false;
            last = now;
        }
        else if (external_storage_is_mounted())
        {
            s_warned = false;
        }

        if (due)
        {
            flush_ring();
            last = now;
        }

        if (req)
        {
            xSemaphoreGive(s_done);
        }
    }
}

esp_err_t txl_file_start(uint32_t boot_id)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    s_boot_id = boot_id;
    s_done = xSemaphoreCreateBinaryStatic(&s_done_buf);
    s_drain = heap_caps_malloc(TXL_CHUNK,
                               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

    if (s_drain == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    return (xTaskCreate(writer_task, "tx_log", TXL_STACK, NULL, 1, &s_task) ==
            pdPASS) ? ESP_OK : ESP_FAIL;
}

esp_err_t txl_file_flush(uint32_t timeout_ms)
{
    if (s_task == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    (void)xSemaphoreTake(s_done, 0);
    s_req = true;
    xTaskNotifyGive(s_task);
    return (xSemaphoreTake(s_done, pdMS_TO_TICKS(timeout_ms)) == pdTRUE)
               ? ESP_OK : ESP_ERR_TIMEOUT;
}

void txl_priv_file_stats(uint32_t *written, uint32_t *errors, uint32_t *part,
                         uint32_t *pending)
{
    *written = s_written;
    *errors = s_errors;
    *part = s_part;
    *pending = (uint32_t)txl_priv_pending(s_cursor);
}
