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
 * @file tx_log.c
 * @brief The transmit log's ring (PSRAM) and the entry points the hooks
 *        call: format one line into a static buffer, copy it in, both under
 *        a short mutex wait (so no sender carries a line buffer on its own
 *        stack). 2026-12-07, private build.
 */
#include <stdarg.h>
#include <stdio.h>
#include <string.h>
#include <sys/time.h>

#include "esp_attr.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "tx_log.h"
#include "tx_log_core.h"
#include "tx_log_private.h"

#define TXL_LOCK_MS 20 /* a hook never waits longer: the line is dropped */
#define TXL_NOTE_MAX 208

static char s_ring_buf[TXL_RING_BYTES] EXT_RAM_BSS_ATTR; /* PSRAM */
static txl_ring_t s_ring;
static txl_asm_t s_asm;     /* the chip line being put together (small) */
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf; /* internal: FreeRTOS object */
/* formatting scratch, used only with s_lock held */
static char s_line[TXL_LINE_MAX];
static char s_scratch[TXL_NOTE_MAX];
static volatile bool s_ready;
static volatile bool s_clock_valid;
static uint64_t s_view_floor; /* tx_log_clear(): reads start here */
static uint32_t s_lines;
static uint32_t s_lock_drops; /* atomic */

static uint32_t uptime_ms(void)
{
    return (uint32_t)(esp_timer_get_time() / 1000);
}

/** Epoch of a line whose uptime was @p up; -1 while the clock is not set. */
static int64_t epoch_for(uint32_t up)
{
    struct timeval tv;

    if (!s_clock_valid || gettimeofday(&tv, NULL) != 0)
    {
        return -1;
    }

    return (int64_t)tv.tv_sec * 1000 + tv.tv_usec / 1000 -
           (int64_t)(uptime_ms() - up);
}

/** Lock held. */
static void put_line(uint32_t up, const char *task, const char *kind,
                     const char *payload)
{
    size_t n = txl_fmt_line(s_line, sizeof(s_line), up, epoch_for(up), task,
                            kind, payload);

    if (n > 0 && txl_ring_push(&s_ring, s_line, n))
    {
        s_lines++;

        /* only on CROSSING the mark, and only when the writer can act on
         * it (card in, not suspended, not backing off): a stuck cursor
         * would otherwise wake it on every line */
        uint64_t pending = txl_ring_pending(&s_ring, s_ring.watch);

        if (pending >= TXL_HIWATER && pending - n < TXL_HIWATER &&
            txl_file_armed())
        {
            txl_file_kick(); /* a busy bus must not outrun the card */
        }
    }
}

static void chip_line_cb(void *ctx, uint32_t up, const char *task,
                         const char *payload)
{
    (void)ctx;
    put_line(up, task, "chip", payload);
}

/** Take the ring lock; @p count: a miss is a lost line. */
static bool lock_take(bool count)
{
    if (!s_ready)
    {
        return false;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(TXL_LOCK_MS)) != pdTRUE)
    {
        if (count)
        {
            __atomic_fetch_add(&s_lock_drops, 1u, __ATOMIC_RELAXED);
        }

        return false;
    }

    return true;
}

esp_err_t tx_log_init(void)
{
    if (s_ready)
    {
        return ESP_OK;
    }

    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    txl_ring_init(&s_ring, s_ring_buf, sizeof(s_ring_buf));
    txl_asm_init(&s_asm);
    s_ready = true;
    return txl_file_start();
}

void tx_log_chip_bytes(const uint8_t *data, size_t len)
{
    const char *task;

    if (data == NULL || len == 0)
    {
        return;
    }

    task = pcTaskGetName(NULL);

    if (!lock_take(true))
    {
        return;
    }

    txl_asm_feed(&s_asm, uptime_ms(), task, data, len, chip_line_cb, NULL);
    xSemaphoreGive(s_lock);
}

void tx_log_can_frame(uint32_t id, bool ext, bool rtr, uint8_t dlc,
                      const uint8_t *data)
{
    const char *task = pcTaskGetName(NULL);

    if (!lock_take(true))
    {
        return;
    }

    txl_fmt_can(s_scratch, 48, id, ext, rtr, dlc, data);
    put_line(uptime_ms(), task, "can", s_scratch);
    xSemaphoreGive(s_lock);
}

void tx_log_note_text(const char *text)
{
    const char *task = pcTaskGetName(NULL);

    if (text != NULL && lock_take(true))
    {
        put_line(uptime_ms(), task, "note", text);
        xSemaphoreGive(s_lock);
    }
}

void tx_log_note(const char *fmt, ...)
{
    const char *task = pcTaskGetName(NULL);
    va_list ap;

    if (!lock_take(true))
    {
        return;
    }

    va_start(ap, fmt);
    vsnprintf(s_scratch, sizeof(s_scratch), fmt, ap);
    va_end(ap);
    put_line(uptime_ms(), task, "note", s_scratch);
    xSemaphoreGive(s_lock);
}

void tx_log_set_clock_valid(bool valid)
{
    s_clock_valid = valid;
}

size_t txl_priv_note_line(char *out, size_t cap, const char *text)
{
    uint32_t up = uptime_ms();

    return txl_fmt_line(out, cap, up, epoch_for(up), pcTaskGetName(NULL),
                        "note", text);
}

void txl_priv_housekeeping(bool force)
{
    if (!lock_take(false))
    {
        return; /* the next lap: not a lost line */
    }

    if (txl_asm_pending(&s_asm) &&
        (force || uptime_ms() - s_asm.t_ms > 1000u))
    {
        txl_asm_flush(&s_asm, chip_line_cb, NULL);
    }

    xSemaphoreGive(s_lock);
}

size_t txl_priv_read(uint64_t *cursor, char *out, size_t cap)
{
    size_t n = 0;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        n = txl_ring_read(&s_ring, cursor, out, cap);
        xSemaphoreGive(s_lock);
    }

    return n;
}

uint64_t txl_priv_pending(uint64_t cursor)
{
    uint64_t n = 0;

    if (s_ready && xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        n = txl_ring_pending(&s_ring, cursor);
        xSemaphoreGive(s_lock);
    }

    return n;
}

void txl_priv_set_watch(uint64_t cursor)
{
    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        s_ring.watch = cursor;
        xSemaphoreGive(s_lock);
    }
}

uint32_t txl_priv_take_lost(void)
{
    uint32_t n = 0;

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        n = txl_ring_take_lost(&s_ring);
        xSemaphoreGive(s_lock);
    }

    return n;
}

size_t tx_log_read(char *out, size_t cap, uint64_t *cursor)
{
    size_t n = 0;

    if (!s_ready || out == NULL || cursor == NULL)
    {
        return 0;
    }

    if (xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        if (*cursor < s_view_floor)
        {
            *cursor = s_view_floor;
        }

        n = txl_ring_read(&s_ring, cursor, out, cap);
        xSemaphoreGive(s_lock);
    }

    return n;
}

void tx_log_clear(void)
{
    if (s_ready && xSemaphoreTake(s_lock, pdMS_TO_TICKS(1000)) == pdTRUE)
    {
        s_view_floor = s_ring.end;
        xSemaphoreGive(s_lock);
    }
}

esp_err_t tx_log_flush(uint32_t timeout_ms)
{
    return s_ready ? txl_file_flush(timeout_ms) : ESP_ERR_INVALID_STATE;
}

esp_err_t tx_log_suspend_files(uint32_t timeout_ms)
{
    return s_ready ? txl_file_suspend(timeout_ms) : ESP_ERR_INVALID_STATE;
}

void tx_log_resume_files(void)
{
    if (s_ready)
    {
        txl_file_resume();
    }
}

void tx_log_get_stats(tx_log_stats_t *out)
{
    memset(out, 0, sizeof(*out));
    out->lines = s_lines;
    out->dropped_lines = s_ring.dropped_lines;
    out->lock_drops = __atomic_load_n(&s_lock_drops, __ATOMIC_RELAXED);
    txl_priv_file_stats(&out->bytes_written, &out->write_errors,
                        &out->file_part, &out->ring_pending,
                        &out->lost_lines);
}
