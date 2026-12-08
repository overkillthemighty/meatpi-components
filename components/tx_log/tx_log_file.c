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
 *        /sd/txlog/tx_<id>_<part>.csv every 10 s, at 8 KB pending (the ring
 *        wakes it), or on tx_log_flush(). Each flush is open -> write ->
 *        fflush+fsync -> close (the log_sinks file sink's pattern: no handle
 *        is held, a card yank costs nothing, the file is always
 *        downloadable).
 *
 *        The id is a run counter kept ON THE CARD (next_id): the restart
 *        tracker's boot number restarts at 1 after a power cycle. One id per
 *        boot, a new part at 768 KB, a new id after part 99; the oldest
 *        files go past 60, never the boot being written, and before a new
 *        file is opened. A write error closes the file and starts a new part
 *        (no fragments continued); a failing card is retried every 30 s.
 *        Card absent: the ring keeps the lines, one W line.
 *
 *        A flush is a sequence number: the caller counts one up, the writer
 *        records the number it had seen once its write is done. The sleep
 *        path suspends the writer (a mutex it holds around every open /
 *        write / close) so the card is never unmounted under it.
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
#define TXL_COUNTER    TXL_DIR "/next_id"
#define TXL_FLUSH_MS   10000u
#define TXL_BACKOFF_MS 30000u
#define TXL_FILE_CAP   (768u * 1024u)
#define TXL_KEEP_FILES 60
#define TXL_SCAN_MAX   256
#define TXL_CHUNK      1024u
#define TXL_STACK      6144 /* internal: FATFS writes (the log_sinks size) */

#define BIT_FLUSH 0x01u
#define BIT_KICK  0x02u

static const char *TAG = "tx_log";

static TaskHandle_t s_task;
static SemaphoreHandle_t s_sd;       /* held by the writer around the card */
static StaticSemaphore_t s_sd_buf;   /* internal: FreeRTOS object */
static uint32_t s_suspended;         /* atomic; set under s_sd, or by force */
static uint32_t s_armed;             /* atomic: the writer can act on a kick */
static uint32_t s_req_seq;           /* atomic: flushes asked for */
static uint32_t s_done_seq;          /* atomic: flushes the writer finished */
static uint8_t *s_drain;      /* TXL_CHUNK, internal DMA-capable heap */
static uint32_t s_keys[TXL_SCAN_MAX]; /* writer only: the dir scan */
static uint64_t s_cursor;     /* the ring offset the card has */
static uint32_t s_id;         /* this boot's id; 0 = not chosen yet */
static uint32_t s_part;
static uint32_t s_written;
static uint32_t s_errors;
static uint32_t s_lost_total;
static uint32_t s_lost_pending; /* lost lines the file has no note for yet */
static bool s_warned;

static void path_for(char *out, size_t cap, uint32_t id, uint32_t part)
{
    char name[32];

    txl_file_name(name, sizeof(name), id, part);
    snprintf(out, cap, TXL_DIR "/%s", name);
}

/** Scan the directory: our file keys into s_keys, the highest id found. */
static int scan_files(uint32_t *max_id)
{
    DIR *dir = opendir(TXL_DIR);
    int n = 0;

    *max_id = 0;

    if (dir == NULL)
    {
        return 0;
    }

    struct dirent *e;

    while ((e = readdir(dir)) != NULL)
    {
        uint32_t key;

        if (!txl_file_key(e->d_name, &key))
        {
            continue;
        }

        if (key / 100u > *max_id)
        {
            *max_id = key / 100u;
        }

        if (n < TXL_SCAN_MAX)
        {
            s_keys[n++] = key;
        }
    }

    closedir(dir);
    return n;
}

/** Make room for one more file: delete the oldest past TXL_KEEP_FILES,
 *  never this boot's. */
static void prune(void)
{
    uint32_t max_id;
    int n = scan_files(&max_id);
    int victims = txl_prune_select(s_keys, n, TXL_KEEP_FILES - 1, s_id);

    for (int i = 0; i < victims; i++)
    {
        char path[64];

        path_for(path, sizeof(path), s_keys[i] / 100u, s_keys[i] % 100u);
        unlink(path);
    }
}

/** Choose a new id: the card's counter, or one above the highest file. The
 *  counter is written back (fsync) as id + 1. */
static void acquire_id(void)
{
    uint32_t counter = 0;
    uint32_t max_id;
    FILE *f;

    mkdir(TXL_DIR, 0775);
    f = fopen(TXL_COUNTER, "r");

    if (f != NULL)
    {
        unsigned v = 0;

        if (fscanf(f, "%u", &v) == 1 && v < TXL_ID_LIMIT)
        {
            counter = v; /* out of range = as if missing */
        }

        fclose(f);
    }

    (void)scan_files(&max_id);
    s_id = txl_choose_id(counter, max_id);
    s_part = 0;
    f = fopen(TXL_COUNTER, "w");

    if (f != NULL)
    {
        fprintf(f, "%lu\n", (unsigned long)(s_id + 1u));
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }
}

/** The next part of this boot's file; past part 99 a new id. */
static void next_part(void)
{
    if (s_part >= 99)
    {
        acquire_id();
    }
    else
    {
        s_part++;
    }
}

/** Open this boot's current part for append; its size in *size. A part that
 *  does not exist yet is created after the pruning, never before. */
static FILE *open_part(uint32_t *size)
{
    char path[64];
    struct stat st;

    mkdir(TXL_DIR, 0775);
    path_for(path, sizeof(path), s_id, s_part);

    if (stat(path, &st) == 0)
    {
        *size = (uint32_t)st.st_size;
    }
    else
    {
        *size = 0;
        prune();
    }

    return fopen(path, "a");
}

/** Write the gap note (lost lines) into @p f. */
static bool write_lost_note(FILE *f, uint32_t *fsize)
{
    char text[40];
    char line[TXL_LINE_MAX];

    snprintf(text, sizeof(text), "txlog lost %lu lines",
             (unsigned long)s_lost_pending);

    size_t n = txl_priv_note_line(line, sizeof(line), text);

    if (fwrite(line, 1, n, f) != n)
    {
        return false;
    }

    *fsize += (uint32_t)n;
    s_lost_pending = 0;
    return true;
}

/** Append everything new to the card. false: the card failed us. */
static bool flush_ring(void)
{
    FILE *f = NULL;
    uint32_t fsize = 0;
    bool ok = true;

    if (s_id == 0)
    {
        acquire_id();
    }

    for (;;)
    {
        if (__atomic_load_n(&s_suspended, __ATOMIC_ACQUIRE))
        {
            break; /* the sleep path wants the card: stop between chunks */
        }

        uint32_t lost = txl_priv_take_lost();

        s_lost_pending += lost;
        s_lost_total += lost;

        uint64_t next = s_cursor;
        size_t n = txl_priv_read(&next, (char *)s_drain, TXL_CHUNK);

        if (n == 0)
        {
            break;
        }

        if (f != NULL && txl_rotate_needed(fsize, (uint32_t)n, TXL_FILE_CAP))
        {
            fclose(f);
            f = NULL;
            next_part();
        }

        if (f == NULL)
        {
            f = open_part(&fsize);

            if (f == NULL)
            {
                s_errors++;
                ok = false;
                break;
            }

            if (txl_rotate_needed(fsize, (uint32_t)n, TXL_FILE_CAP))
            {
                fclose(f); /* this boot's file is full: the next part */
                f = NULL;
                next_part();
                continue;
            }
        }

        if ((s_lost_pending > 0 && !write_lost_note(f, &fsize)) ||
            fwrite(s_drain, 1, n, f) != n)
        {
            s_errors++;
            fclose(f); /* never continue a file after a failed write */
            f = NULL;
            next_part();
            tx_log_note("txlog write error, next part %lu",
                        (unsigned long)s_part);
            ok = false;
            break;
        }

        fsize += (uint32_t)n;
        s_written += (uint32_t)n;
        s_cursor = next;
        txl_priv_set_watch(next);
    }

    if (f != NULL)
    {
        fflush(f);
        fsync(fileno(f));
        fclose(f);
    }

    return ok;
}

static bool due_now(uint64_t pending, TickType_t now, TickType_t last)
{
    return pending >= TXL_HIWATER ||
           (pending > 0 && (now - last) >= pdMS_TO_TICKS(TXL_FLUSH_MS));
}

/** One writer pass under the card mutex. Returns false on a card failure. */
static bool write_pass(void)
{
    bool ok = true;

    xSemaphoreTake(s_sd, portMAX_DELAY);

    if (__atomic_load_n(&s_suspended, __ATOMIC_ACQUIRE))
    {
        /* the sleep path owns the card now */
    }
    else if (!external_storage_is_mounted())
    {
        if (!s_warned)
        {
            s_warned = true;
            ESP_LOGW(TAG, "no SD card: the transmit log stays in RAM");
        }
    }
    else
    {
        s_warned = false;
        ok = flush_ring();
    }

    xSemaphoreGive(s_sd);
    return ok;
}

static void writer_task(void *arg)
{
    TickType_t last = xTaskGetTickCount();
    TickType_t failed_at = 0;
    bool backoff = false;

    (void)arg;

    for (;;)
    {
        uint32_t bits = 0;

        xTaskNotifyWait(0, 0xFFFFFFFFu, &bits, pdMS_TO_TICKS(1000));

        /* the sequence is read AFTER the wake: a flush asked for before
         * this read is covered by the write below */
        uint32_t target = __atomic_load_n(&s_req_seq, __ATOMIC_ACQUIRE);
        bool req = (bits & BIT_FLUSH) != 0 ||
                   (int32_t)(target - __atomic_load_n(&s_done_seq,
                                                      __ATOMIC_ACQUIRE)) > 0;

        txl_priv_housekeeping(req);

        TickType_t now = xTaskGetTickCount();
        bool backing = backoff && (now - failed_at) <
                                      pdMS_TO_TICKS(TXL_BACKOFF_MS);

        __atomic_store_n(&s_armed,
                         (!backing && external_storage_is_mounted() &&
                          !__atomic_load_n(&s_suspended, __ATOMIC_RELAXED))
                             ? 1u : 0u, __ATOMIC_RELAXED);
        bool due = req || due_now(txl_priv_pending(s_cursor), now, last);

        if (backing && !req)
        {
            due = false; /* a card that failed: not every second */
        }

        if (due)
        {
            backoff = !write_pass();
            failed_at = now;
            last = now;
        }

        if (req)
        {
            __atomic_store_n(&s_done_seq, target, __ATOMIC_RELEASE);
        }
    }
}

esp_err_t txl_file_start(void)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    s_sd = xSemaphoreCreateMutexStatic(&s_sd_buf);
    s_drain = heap_caps_malloc(TXL_CHUNK,
                               MALLOC_CAP_INTERNAL | MALLOC_CAP_DMA);

    if (s_drain == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    return (xTaskCreate(writer_task, "tx_log", TXL_STACK, NULL, 1, &s_task) ==
            pdPASS) ? ESP_OK : ESP_FAIL;
}

bool txl_file_armed(void)
{
    return __atomic_load_n(&s_armed, __ATOMIC_RELAXED) != 0;
}

void txl_file_kick(void)
{
    if (s_task != NULL)
    {
        xTaskNotify(s_task, BIT_KICK, eSetBits);
    }
}

esp_err_t txl_file_flush(uint32_t timeout_ms)
{
    if (s_task == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t seq = __atomic_add_fetch(&s_req_seq, 1u, __ATOMIC_ACQ_REL);
    TickType_t start = xTaskGetTickCount();

    xTaskNotify(s_task, BIT_FLUSH, eSetBits);

    while ((int32_t)(__atomic_load_n(&s_done_seq, __ATOMIC_ACQUIRE) - seq) < 0)
    {
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout_ms))
        {
            return ESP_ERR_TIMEOUT;
        }

        vTaskDelay(1);
    }

    return ESP_OK;
}

esp_err_t txl_file_suspend(uint32_t timeout_ms)
{
    /* one budget: two thirds for the flush, the rest for the writer's lock */
    uint32_t flush_ms = timeout_ms / 3u * 2u;
    esp_err_t err = txl_file_flush(flush_ms);

    /* set first, taken or not: a pass still running stops between chunks */
    __atomic_store_n(&s_suspended, 1u, __ATOMIC_RELEASE);

    if (s_sd == NULL ||
        xSemaphoreTake(s_sd, pdMS_TO_TICKS(timeout_ms - flush_ms)) != pdTRUE)
    {
        return ESP_ERR_TIMEOUT; /* the writer is still inside a write */
    }

    xSemaphoreGive(s_sd);
    return err;
}

void txl_file_resume(void)
{
    if (s_sd != NULL && xSemaphoreTake(s_sd, portMAX_DELAY) == pdTRUE)
    {
        __atomic_store_n(&s_suspended, 0u, __ATOMIC_RELEASE);
        xSemaphoreGive(s_sd);
    }
}

void txl_priv_file_stats(uint32_t *written, uint32_t *errors, uint32_t *part,
                         uint32_t *pending, uint32_t *lost)
{
    *written = s_written;
    *errors = s_errors;
    *part = s_part;
    *pending = (uint32_t)txl_priv_pending(s_cursor);
    *lost = s_lost_total;
}
