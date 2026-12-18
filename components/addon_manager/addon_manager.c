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
 * @file addon_manager.c
 * @brief The engine: the add-ons found in /data/addons, the one
 *        addon_run task that runs them, their stops and restarts, and its
 *        place in the boot (an ext_manager pack of the base build).
 */
#include "addon_manager.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "event_manager.h"
#include "ext_manager.h"
#include "filesystem.h"
#include "log_manager.h"
#include "restart_tracker.h"

#include "addon_manager_private.h"

#define ADDON_TASK_STACK  (16 * 1024)   /* bytes: Berry's parser recurses */
#define ADDON_TASK_PRIO   3
#define ADDON_TASK_CORE   1
#define ADDON_TASK_NAME   ADDON_MANAGER_TASK_NAME /* recovery mode asks */
#define ADDON_INBOX_LEN   32
#define ADDON_STOP_WAIT_MS 3000       /* a main file runs 2 s at most */
#define ADDON_TIMERS_PER_PASS 16        /* then the inbox is looked at   */

static const char *TAG = "addon_manager";

typedef enum
{
    ADDON_MSG_STOP_ALL = 1,             /* sleep: every add-on stops      */
    ADDON_MSG_WAKE,                     /* an action waits (addon_reg.c)  */
    ADDON_MSG_SERIAL,                   /* the serial port (addon_serial.c) */
} addon_msg_kind_t;

typedef struct
{
    uint8_t  kind;
    uint8_t  slot;
    uint16_t pad;
    uint32_t arg;
} addon_msg_t;

static addon_slot_t s_slots[ADDON_MAX] EXT_RAM_BSS_ATTR;
static size_t s_n_slots EXT_RAM_BSS_ATTR;
static addon_timers_t s_timers EXT_RAM_BSS_ATTR;
static addon_keys_t s_keys EXT_RAM_BSS_ATTR;
static char s_path[64] EXT_RAM_BSS_ATTR;
static char s_json[ADDON_MANIFEST_MAX] EXT_RAM_BSS_ATTR;

static StaticTask_t s_tcb;                          /* internal: TCB      */
static StackType_t s_stack[ADDON_TASK_STACK] EXT_RAM_BSS_ATTR;
static StaticQueue_t s_inbox_obj;                   /* internal: FreeRTOS */
static uint8_t s_inbox_buf[ADDON_INBOX_LEN * sizeof(addon_msg_t)]
    EXT_RAM_BSS_ATTR;
static StaticSemaphore_t s_done_obj;                /* internal: FreeRTOS */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */

static QueueHandle_t s_inbox EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_done EXT_RAM_BSS_ATTR;
static TaskHandle_t s_task EXT_RAM_BSS_ATTR;
static bool s_inited EXT_RAM_BSS_ATTR;
static bool s_halted EXT_RAM_BSS_ATTR;              /* stopped for sleep  */
static volatile bool s_stop_pending EXT_RAM_BSS_ATTR; /* a STOP_ALL waits */

/* ---- shared with the other files --------------------------------------- */

addon_slot_t *addon_slot(uint8_t i)
{
    return (i < ADDON_MAX) ? &s_slots[i] : NULL;
}

uint8_t addon_slot_index(const addon_slot_t *s)
{
    return (uint8_t)(s - s_slots);
}

size_t addon_slot_count(void)
{
    return s_n_slots;
}

void addon_wake(void)
{
    addon_msg_t msg = { .kind = ADDON_MSG_WAKE };

    /* never waits: a full inbox is looked at anyway */
    if (s_inbox != NULL)
    {
        (void)xQueueSend(s_inbox, &msg, 0);
    }
}

void addon_wake_serial(void)
{
    addon_msg_t msg = { .kind = ADDON_MSG_SERIAL };

    if (s_inbox != NULL)
    {
        (void)xQueueSend(s_inbox, &msg, 0);
    }
}

int64_t addon_now_ms(void)
{
    return esp_timer_get_time() / 1000;
}

void addon_lock(void)
{
    portENTER_CRITICAL(&s_mux);
}

void addon_unlock(void)
{
    portEXIT_CRITICAL(&s_mux);
}

addon_timers_t *addon_timers(void)
{
    return &s_timers;
}

addon_keys_t *addon_keys(void)
{
    return &s_keys;
}

/* ---- state changes (under the lock: GET /api/addons reads them) -------- */

static void set_state(addon_slot_t *s, addon_state_t st, addon_reason_t why,
                      const char *detail)
{
    addon_lock();
    s->state = st;
    s->reason = why;

    if (detail != s->detail)
    {
        snprintf(s->detail, sizeof(s->detail), "%s", detail ? detail : "");
    }

    addon_unlock();
}

static void publish_stopped(const addon_slot_t *s)
{
    em_event_t ev;

    memset(&ev, 0, sizeof(ev));
    snprintf(ev.source, sizeof(ev.source), "addon");
    snprintf(ev.name, sizeof(ev.name), "stopped");
    ev.kv[ev.n++] = em_kv_str("id", s->man.id);
    ev.kv[ev.n++] = em_kv_str("reason", addon_reason_name(s->reason));
    (void)event_manager_publish(&ev);
}

/** The engine stops @p s for @p why: its statuses go false and its values
 *  missing, its VM goes, then it starts again in 10 s, or stays off until
 *  the next boot after its third crash in 10 min. */
void addon_crash(addon_slot_t *s, addon_reason_t why)
{
    addon_reg_stopped(s);
    addon_serial_stopped(s);            /* before its VM: its buffer */

    size_t left = addon_vm_stop(s);
    int64_t now = addon_now_ms();

    addon_kv_close(s);                  /* its store written if it changed */
    bool off = addon_crash_record(&s->crashes, now);

    if (left > 0)
    {
        ESP_LOGW(TAG, "%s: its VM left %u bytes behind", s->man.id,
                 (unsigned)left);
    }

    s->restart_ms = off ? 0 : now + ADDON_RESTART_DELAY_MS;
    set_state(s, off ? ADDON_STATE_DISABLED : ADDON_STATE_CRASHED, why,
              s->detail);
    ESP_LOGW(TAG, "%s stopped (%s: %s)%s", s->man.id, addon_reason_name(why),
             s->detail, off ? ": off until the next boot, its third crash "
             "in 10 minutes" : ": it starts again in 10 s");
    publish_stopped(s);
}

/* ---- loading ------------------------------------------------------------ */

static esp_err_t read_file(const addon_slot_t *s, const char *file,
                           char **out, size_t *len, size_t max)
{
    size_t size = 0;

    snprintf(s_path, sizeof(s_path), ADDON_ROOT "/%s/%s", s->dir, file);

    esp_err_t err = filesystem_size(s_path, &size);

    if (err != ESP_OK)
    {
        return err;
    }

    if (size > max)
    {
        return ESP_ERR_INVALID_SIZE;
    }

    char *buf = (*out != NULL) ? *out
                               : heap_caps_malloc(size + 1, MALLOC_CAP_SPIRAM);

    if (buf == NULL)
    {
        return ESP_ERR_NO_MEM;
    }

    err = filesystem_read(s_path, buf, size + 1, len);

    if (err != ESP_OK && buf != *out)
    {
        heap_caps_free(buf);
        return err;
    }

    *out = buf;
    return err;
}

static void start_one(addon_slot_t *s)
{
    char *src = NULL;
    size_t len = 0;
    esp_err_t err = read_file(s, s->man.main, &src, &len, ADDON_SRC_MAX);

    if (err != ESP_OK)
    {
        snprintf(s->detail, sizeof(s->detail), "%s %s", s->man.main,
                 (err == ESP_ERR_INVALID_SIZE) ? "is larger than 96 KB"
                 : (err == ESP_ERR_NOT_FOUND) ? "is missing"
                 : "could not be read");
        s->restart_ms = 0;
        set_state(s, ADDON_STATE_INVALID, ADDON_REASON_LOAD, s->detail);
        ESP_LOGW(TAG, "%s not started: %s", s->man.id, s->detail);
        return;
    }

    s->detail[0] = '\0';
    s->warnings = 0;
    s->serial_why[0] = '\0';
    s->undeclared_warned = false;
    s->src_total = (uint32_t)len;       /* load() adds to it, 96 KB in all */
    addon_kv_open(s);

    addon_reason_t why = addon_vm_start(s, src, len);

    heap_caps_free(src);

    if (why != ADDON_REASON_NONE)
    {
        addon_crash(s, why);
        return;
    }

    s->started_ms = addon_now_ms();
    s->restart_ms = 0;
    set_state(s, ADDON_STATE_RUNNING, ADDON_REASON_NONE, "");
    addon_lock();
    addon_hs_start(&s->hs);             /* rules' actions are taken now */
    addon_unlock();
    ESP_LOGI(TAG, "%s %s running (%u of %u KB of PSRAM, %u bytes compiled "
             "in %u ms)", s->man.id, s->man.version,
             (unsigned)(s->mem.used / 1024), (unsigned)s->man.psram_kb,
             (unsigned)len, (unsigned)s->compile_ms);
}

/** Accept or refuse the add-on in folder @p dir (boot, main's task). */
static void read_manifest(addon_slot_t *s)
{
    char *json = s_json;
    size_t len = 0;
    esp_err_t err = read_file(s, "manifest.json", &json, &len,
                              ADDON_MANIFEST_MAX - 1);

    s->state = ADDON_STATE_INVALID;
    s->reason = ADDON_REASON_MANIFEST;
    snprintf(s->man.id, sizeof(s->man.id), "%s", s->dir);

    if (err != ESP_OK)
    {
        snprintf(s->detail, sizeof(s->detail), "manifest.json %s",
                 (err == ESP_ERR_INVALID_SIZE) ? "is larger than 4 KB"
                 : (err == ESP_ERR_NOT_FOUND) ? "is missing"
                 : "could not be read");
    }
    else if (addon_manifest_parse(json, len, &s->man, s->detail,
                                  sizeof(s->detail)) != ESP_OK)
    {
        snprintf(s->man.id, sizeof(s->man.id), "%s", s->dir);
    }
    else if (strcmp(s->man.id, s->dir) != 0)
    {
        snprintf(s->detail, sizeof(s->detail), "its id is not the name of "
                 "its folder");
    }
    else if (!addon_reg_hooks(s))
    {
        /* its id or a status is the firmware's (its events would speak
           for a component), or it asks for more than is free: refused
           whole, nothing of it registered (s->detail says why) */
    }
    else
    {
        s->state = ADDON_STATE_LOADED;
        s->reason = ADDON_REASON_NONE;
        s->detail[0] = '\0';
        return;
    }

    ESP_LOGW(TAG, "%s refused: %s", s->dir, s->detail);
}

static esp_err_t on_entry(const char *name, bool is_dir, size_t size,
                          void *ctx)
{
    (void)size;
    (void)ctx;

    if (!is_dir)
    {
        return ESP_OK;
    }

    if (s_n_slots >= ADDON_MAX)
    {
        ESP_LOGW(TAG, "%s not loaded: %d add-ons at most", name, ADDON_MAX);
        return ESP_OK;
    }

    if (!addon_id_ok(name))
    {
        ESP_LOGW(TAG, "folder %s skipped: an add-on's folder is its id "
                 "(1 to 15 of a-z, 0-9 and _)", name);
        return ESP_OK;
    }

    addon_slot_t *s = &s_slots[s_n_slots++];

    memset(s, 0, sizeof(*s));
    snprintf(s->dir, sizeof(s->dir), "%s", name);
    return ESP_OK;
}

/* ---- the task ----------------------------------------------------------- */

static void stop_all(addon_reason_t why)
{
    for (size_t i = 0; i < s_n_slots; i++)
    {
        addon_slot_t *s = &s_slots[i];

        if (s->vm != NULL || s->state == ADDON_STATE_CRASHED)
        {
            addon_reg_stopped(s);
            addon_serial_stopped(s);
            (void)addon_vm_stop(s);
            addon_kv_close(s);
            s->restart_ms = 0;
            set_state(s, ADDON_STATE_STOPPED, why, "");
        }
    }
}

/* a stop waits: it goes first (sleep is not kept waiting). Not any
   message: an action's WAKE must not hold back starts, timers or the
   other actions */
static bool stop_waiting(void)
{
    return s_stop_pending;
}

static void run_due(int64_t now)
{
    addon_timer_t t;

    for (int k = 0; k < ADDON_TIMERS_PER_PASS && !stop_waiting() &&
                    addon_timers_pop_due(&s_timers, now, &t); k++)
    {
        addon_slot_t *s = &s_slots[t.slot];
        addon_reason_t why = addon_vm_timer(s, &t);

        if (why != ADDON_REASON_NONE)
        {
            addon_crash(s, why);
        }

        now = addon_now_ms();
    }

    for (size_t i = 0; i < s_n_slots; i++)
    {
        addon_slot_t *s = &s_slots[i];

        addon_kv_flush(s, false);       /* a store's change, 10 s apart */

        if (s->state == ADDON_STATE_CRASHED && s->restart_ms != 0 &&
            s->restart_ms <= now && !stop_waiting())
        {
            start_one(s);
        }
    }
}

static TickType_t next_wait(void)
{
    int64_t now = addon_now_ms();
    int64_t due = now + 1000; /* a look at least every second */
    int64_t t;

    /* a stop goes first: nothing else runs until its message lands (it
       is in the inbox already, or on its way; a failed send lowers the
       flag), so block a little instead of looking again at once */
    if (stop_waiting())
    {
        return pdMS_TO_TICKS(10) + 1;
    }

    if (addon_reg_actions_waiting() || addon_serial_waiting())
    {
        return 0;
    }

    if (addon_timers_next(&s_timers, &t) && t < due)
    {
        due = t;
    }

    for (size_t i = 0; i < s_n_slots; i++)
    {
        if (s_slots[i].restart_ms != 0 && s_slots[i].restart_ms < due)
        {
            due = s_slots[i].restart_ms;
        }
    }

    return (due <= now) ? 0 : pdMS_TO_TICKS((uint32_t)(due - now));
}

static void addon_task(void *arg)
{
    (void)arg;
    addon_vm_install_hooks(xTaskGetCurrentTaskHandle());

    for (size_t i = 0; i < s_n_slots; i++)
    {
        if (s_slots[i].state == ADDON_STATE_LOADED && !stop_waiting())
        {
            start_one(&s_slots[i]);
        }
    }

    while (true)
    {
        addon_msg_t msg;

        if (xQueueReceive(s_inbox, &msg, s_halted ? portMAX_DELAY
                                                  : next_wait()) == pdTRUE &&
            msg.kind == ADDON_MSG_STOP_ALL)
        {
            stop_all(ADDON_REASON_SLEEP);
            s_halted = true;
            s_stop_pending = false;
            (void)xSemaphoreGive(s_done);
        }

        if (!s_halted)
        {
            /* the rules' actions first: a rule waits on them */
            addon_reg_run_actions(stop_waiting);
            addon_serial_run(stop_waiting);
            run_due(addon_now_ms());
        }
    }
}

/* ---- lifecycle ---------------------------------------------------------- */

esp_err_t addon_manager_init(void)
{
    static const log_descriptor_t LOG = { "addon_manager", ESP_LOG_INFO };
    static const em_key_decl_t KEYS[] =
    {
        { "id", EM_VAL_STR },
        { "reason", EM_VAL_STR },
    };
    static const em_source_decl_t STOPPED =
    {
        .source = "addon", .name = "stopped",
        .description = "an add-on was stopped by the engine (its reason: "
                       "exception, timeout, cpu, oom)",
        .keys = KEYS, .n_keys = 2,
    };

    if (s_inited)
    {
        return ESP_OK;
    }

    s_inited = true;
    (void)log_manager_register(&LOG);
    (void)event_manager_declare_source(&STOPPED);

    /* the manifests here, not at start: what an add-on offers (statuses,
       events, actions, values, settings) is registered before the settings
       apply pass, so rules and the LED table can name it. The firmware's
       own entries are in by now (ext_manager_init_late runs after every
       component's init), so what is free is known */
    addon_timers_init(&s_timers);
    s_n_slots = 0;

    if (filesystem_list(ADDON_ROOT, on_entry, NULL) == ESP_OK)
    {
        for (size_t i = 0; i < s_n_slots; i++)
        {
            read_manifest(&s_slots[i]);
        }
    }

    return addon_http_register();
}

/** Recovery mode (restart_tracker): every add-on stays registered, so the
 *  rules that name its actions and events still load, and none is started.
 *  Until a user clears it (POST /api/recovery/clear) and restarts. */
static bool held_in_recovery(void)
{
    const char *why = restart_tracker_recovery_check(ADDON_TASK_NAME);

    if (why == NULL)
    {
        return false;
    }

    size_t held = 0;

    for (size_t i = 0; i < s_n_slots; i++)
    {
        if (s_slots[i].state == ADDON_STATE_LOADED)
        {
            set_state(&s_slots[i], ADDON_STATE_SKIPPED, ADDON_REASON_RECOVERY,
                      "recovery mode: not started");
            held++;
        }
    }

    ESP_LOGW(TAG, "recovery mode: %u add-on(s) registered, none started (%s)",
             (unsigned)held, why);
    return true;
}

esp_err_t addon_manager_start(void)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    if (held_in_recovery())
    {
        return ESP_OK; /* no task: nothing of an add-on runs */
    }

    if (s_n_slots == 0)
    {
        ESP_LOGI(TAG, "no add-ons in " ADDON_ROOT);
        return ESP_OK;
    }

    s_inbox = xQueueCreateStatic(ADDON_INBOX_LEN, sizeof(addon_msg_t),
                                 s_inbox_buf, &s_inbox_obj);
    s_done = xSemaphoreCreateBinaryStatic(&s_done_obj);
    s_task = xTaskCreateStaticPinnedToCore(addon_task, ADDON_TASK_NAME,
                                           ADDON_TASK_STACK, NULL,
                                           ADDON_TASK_PRIO, s_stack, &s_tcb,
                                           ADDON_TASK_CORE);

    if (s_inbox == NULL || s_done == NULL || s_task == NULL)
    {
        ESP_LOGE(TAG, "the addon_run task could not be created");
        return ESP_FAIL;
    }

    ESP_LOGI(TAG, "%u add-on(s) found in " ADDON_ROOT, (unsigned)s_n_slots);
    return ESP_OK;
}

esp_err_t addon_manager_stop(void)
{
    if (s_task == NULL)
    {
        return ESP_OK;
    }

    addon_msg_t msg = { .kind = ADDON_MSG_STOP_ALL };

    /* a give left by an earlier stop that timed out must not end this
       one's wait early */
    (void)xSemaphoreTake(s_done, 0);
    s_stop_pending = true;              /* addon_run yields between calls */

    if (xQueueSend(s_inbox, &msg, pdMS_TO_TICKS(ADDON_STOP_WAIT_MS)) != pdTRUE)
    {
        /* no stop is coming: addon_run must not keep waiting for one */
        s_stop_pending = false;
        ESP_LOGW(TAG, "the add-ons could not be asked to stop within 3 s");
        return ESP_ERR_TIMEOUT;
    }

    if (xSemaphoreTake(s_done, pdMS_TO_TICKS(ADDON_STOP_WAIT_MS)) != pdTRUE)
    {
        ESP_LOGW(TAG, "the add-ons did not stop within 3 s");
        return ESP_ERR_TIMEOUT;
    }

    return ESP_OK;
}

size_t addon_manager_list(addon_info_t *out, size_t max)
{
    int64_t now = addon_now_ms();
    size_t n = 0;

    addon_lock();

    for (size_t i = 0; i < s_n_slots && n < max; i++, n++)
    {
        const addon_slot_t *s = &s_slots[i];
        addon_info_t *a = &out[n];

        memset(a, 0, sizeof(*a));
        memcpy(a->id, s->man.id, sizeof(a->id));
        memcpy(a->version, s->man.version, sizeof(a->version));
        memcpy(a->detail, s->detail, sizeof(a->detail));
        a->state = s->state;
        a->reason = s->reason;
        a->psram_used = (uint32_t)s->mem.used;
        a->psram_peak = (uint32_t)s->mem.peak;
        a->psram_cap = (uint32_t)s->man.psram_kb * 1024;
        a->cpu = s->man.cpu;
        a->cpu_permille = addon_cpu_duty(&s->cpu, now);
        a->crashes = s->crashes.total;
        a->emits_dropped = s->emit_dropped;
        a->actions_dropped = s->hs.actions_dropped;
        a->perms = s->man.perms;
        a->audits_dropped = s->audits_dropped;
        a->serial_errors = s->serial_errors;
        a->uptime_s = (s->state == ADDON_STATE_RUNNING)
                      ? (uint32_t)((now - s->started_ms) / 1000) : 0;
    }

    addon_unlock();
    return n;
}

/* The engine is a pack of the base build: main calls nothing of it */
WICAN_EXTENSION(addon_manager, 1000,
                .init_late = addon_manager_init,
                .start_late = addon_manager_start,
                .stop = addon_manager_stop);
