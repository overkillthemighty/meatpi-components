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
#include "berry_port.h"
#include "addon_ble.h"
#include "addon_uninstall.h"
#include "addon_disable.h"
#include "addon_publish.h"
#include "addon_restart.h"
#include "addon_wca.h"
#include "addon_kv_sync.h"

#define ADDON_TASK_STACK  (16 * 1024)   /* bytes: Berry's parser recurses */
#define ADDON_CSTACK_SPARE (4 * 1024)   /* below the Berry guard's floor  */
#define ADDON_TASK_PRIO   3
#define ADDON_TASK_CORE   1
#define ADDON_TASK_NAME   ADDON_MANAGER_TASK_NAME /* recovery mode asks */
#define ADDON_INBOX_LEN   32
#define ADDON_TIMERS_PER_PASS 16        /* then the inbox is looked at   */

static const char *TAG = "addon_manager";

typedef enum
{
    ADDON_MSG_STOP_ALL = 1,             /* sleep: every add-on stops      */
    ADDON_MSG_WAKE,                     /* an action waits (addon_reg.c)  */
    ADDON_MSG_SERIAL,                   /* the serial port (addon_serial.c) */
    ADDON_MSG_REMOVE,                   /* uninstall: stop one (slot)     */
    ADDON_MSG_DISABLE,                  /* disable: stop one (slot)       */
    ADDON_MSG_RESTART,                  /* restart one add-on (slot)      */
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

static StaticTask_t s_tcb;                          /* internal: TCB      */
static StackType_t s_stack[ADDON_TASK_STACK] EXT_RAM_BSS_ATTR;
static StaticQueue_t s_inbox_obj;                   /* internal: FreeRTOS */
static uint8_t s_inbox_buf[ADDON_INBOX_LEN * sizeof(addon_msg_t)]
    EXT_RAM_BSS_ATTR;
static StaticSemaphore_t s_done_obj;                /* internal: FreeRTOS */
static StaticSemaphore_t s_rm_obj;                  /* internal: FreeRTOS */
static StaticSemaphore_t s_folder_obj;              /* internal: FreeRTOS */
static SemaphoreHandle_t s_folder;                  /* internal: FreeRTOS */
static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED; /* internal: spinlock */

static QueueHandle_t s_inbox EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_done EXT_RAM_BSS_ATTR;
static SemaphoreHandle_t s_rm_done EXT_RAM_BSS_ATTR; /* a removal is done */
static bool s_rm_busy EXT_RAM_BSS_ATTR;             /* under the lock    */
static TaskHandle_t s_task EXT_RAM_BSS_ATTR;
static bool s_inited EXT_RAM_BSS_ATTR;
static bool s_halted EXT_RAM_BSS_ATTR;              /* stopped for sleep  */
static volatile bool s_stop_pending EXT_RAM_BSS_ATTR; /* a STOP_ALL waits */
static volatile bool s_rm_pending EXT_RAM_BSS_ATTR; /* a REMOVE/DISABLE/RESTART */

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

/* 2026-12-29: the folder lock, see addon_disable.h */
void addon_folder_lock(void)
{
    if (s_folder != NULL)
    {
        (void)xSemaphoreTakeRecursive(s_folder, portMAX_DELAY);
    }
}

bool addon_folder_trylock(void)
{
    return s_folder == NULL || xSemaphoreTakeRecursive(s_folder, 0) == pdTRUE;
}

void addon_folder_unlock(void)
{
    if (s_folder != NULL)
    {
        (void)xSemaphoreGiveRecursive(s_folder);
    }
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

void addon_set_state(addon_slot_t *s, addon_state_t st, addon_reason_t why,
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

static esp_err_t on_entry(const char *name, bool is_dir, size_t size,
                          void *ctx)
{
    (void)size;
    (void)ctx;

    /* 2026-12-29: .inst and .old_<id> (the install's folders) are not
       add-ons */
    if (!is_dir || name[0] == '.')
    {
        return ESP_OK;
    }

    /* the install route's own name: such a folder is never loaded */
    if (strcmp(name, "install") == 0)
    {
        ESP_LOGW(TAG, "folder install skipped: install is reserved for the "
                 "install route");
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

/* the VM, the port and the store of @p s given back (addon_run only) */
void addon_stop_one(addon_slot_t *s, addon_reason_t why)
{
    if (s->vm != NULL || s->state == ADDON_STATE_CRASHED)
    {
        addon_reg_stopped(s);
        addon_serial_stopped(s);
        addon_ble_stopped(s);
        addon_pub_release(s);           /* 2026-12-29: its values go now */
        (void)addon_vm_stop(s);
        addon_kv_close(s);
        s->restart_ms = 0;
        addon_set_state(s, ADDON_STATE_STOPPED, why, "");
    }
}

static void stop_all(addon_reason_t why)
{
    addon_pick_halt();                  /* 2026-12-31: the device picker's search too */
    for (size_t i = 0; i < s_n_slots; i++)
    {
        addon_stop_one(&s_slots[i], why);
    }
}

/* uninstall (2026-12-18): it stops and never starts again; its registrations
   stay (they are init-time) and its slot is free after a restart */
static void remove_one(addon_slot_t *s)
{
    addon_stop_one(s, ADDON_REASON_NONE);
    s->restart_ms = 0;
    addon_set_state(s, ADDON_STATE_REMOVED, ADDON_REASON_NONE,
                    "uninstalled: restart to free the slot");
}

/* disable (2026-12-24): it stops and is not started again (the flag file is
   written by the caller, before this runs); a crashed one keeps its last reason and detail */
static void disable_one(addon_slot_t *s)
{
    bool kept = (s->state == ADDON_STATE_CRASHED ||
                 s->state == ADDON_STATE_DISABLED ||
                 s->state == ADDON_STATE_ENABLED);
    addon_reason_t why = kept ? s->reason : ADDON_REASON_NONE;
    char detail[ADDON_DETAIL_LEN] = "";

    if (kept)
    {
        memcpy(detail, s->detail, sizeof(detail));
    }

    addon_stop_one(s, ADDON_REASON_NONE);
    s->restart_ms = 0;
    addon_lock();
    s->off_by = ADDON_OFF_USER;         /* its flag is written already */
    addon_unlock();
    addon_set_state(s, ADDON_STATE_DISABLED, why, detail);
}

/* the engine's end of addon_manager_remove() and addon_manager_disable() */
static void retire_one(addon_slot_t *s, uint8_t kind)
{
    if (kind == ADDON_MSG_DISABLE)
    {
        disable_one(s);
    }
    else if (kind == ADDON_MSG_RESTART)
    {
        addon_restart_one(s);           /* 2026-12-29, addon_restart.c */
    }
    else
    {
        remove_one(s);
    }
}

/* a stop waits: it goes first (sleep is not kept waiting). Not any
   message: an action's WAKE must not hold back starts, timers or the
   other actions */
static bool stop_waiting(void)
{
    return s_stop_pending || s_rm_pending;
}

bool addon_mgr_stop_wanted(void)
{
    return stop_waiting();
}

/* 2026-12-29: the replaced check and the start's file reads under the
   folder lock (recursive): a swap cannot land between them */
void addon_start_unless_replaced(addon_slot_t *s)
{
    addon_folder_lock();

    if (!addon_park_replaced(s))
    {
        addon_start_one(s);
    }

    addon_folder_unlock();
}

static void run_due(int64_t now)
{
    addon_timer_t t;
    bool sync = addon_kv_sync_wanted(); /* read once: addon_kv_sync.c */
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

        addon_kv_flush(s, sync);        /* 60 s apart; now before a restart */

        if (s->state == ADDON_STATE_CRASHED && s->restart_ms != 0 &&
            s->restart_ms <= now && !stop_waiting())
        {
            addon_start_unless_replaced(s);
        }
    }
    addon_kv_sync_done(sync);           /* a restart waits for the writes above */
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

    if (addon_reg_actions_waiting() || addon_serial_waiting() ||
        addon_ble_waiting())
    {
        return 0;
    }

    if (addon_timers_next(&s_timers, &t) && t < due)
    {
        due = t;
    }

    if (addon_ble_due(&t) && t < due)
    {
        due = t;                        /* a report held back, an on_state */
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
    /* 2026-12-30: deep nesting (json.load of "[[[[...", nested lists printed,
       recursive load()) raises runtime_error instead of overflowing this
       stack; the last 4 KB stay for native code between the checks */
    berry_port_cstack_guard((const uint8_t *)s_stack + ADDON_CSTACK_SPARE);

    for (size_t i = 0; i < s_n_slots; i++)
    {
        if (s_slots[i].state == ADDON_STATE_LOADED && !stop_waiting())
        {
            addon_start_unless_replaced(&s_slots[i]);
        }
    }

    while (true)
    {
        addon_msg_t msg;

        if (xQueueReceive(s_inbox, &msg, s_halted ? portMAX_DELAY
                                                  : next_wait()) == pdTRUE)
        {
            if (msg.kind == ADDON_MSG_STOP_ALL)
            {
                stop_all(ADDON_REASON_SLEEP);
                s_halted = true;
                s_stop_pending = false;
                (void)xSemaphoreGive(s_done);
            }
            else if ((msg.kind == ADDON_MSG_REMOVE ||
                      msg.kind == ADDON_MSG_DISABLE ||
                      msg.kind == ADDON_MSG_RESTART) && msg.slot < s_n_slots)
            {
                retire_one(&s_slots[msg.slot], msg.kind);
                s_rm_pending = false;
                (void)xSemaphoreGive(s_rm_done);
                /* 2026-12-29: addon_run clears busy, after its give: a
                   request that timed out leaves it set until its late message
                   is done, so its give is never credited to the next one */
                addon_lock();
                s_rm_busy = false;
                addon_unlock();
            }
        }

        if (!s_halted)
        {
            /* the rules' actions first: a rule waits on them */
            addon_reg_run_actions(stop_waiting);
            addon_serial_run(stop_waiting);
            addon_ble_run(stop_waiting);
            run_due(addon_now_ms());
        }
    }
}

static esp_err_t retire(uint8_t slot, uint8_t kind)
{
    addon_slot_t *s = addon_slot(slot);

    if (s == NULL || slot >= s_n_slots)
    {
        return ESP_ERR_NOT_FOUND;
    }

    if (s_task == NULL)
    {
        /* no task (no add-on ran, or recovery mode): nothing to stop; and
           nothing that ran to restart */
        if (kind == ADDON_MSG_RESTART)
        {
            return ESP_ERR_INVALID_STATE;
        }

        retire_one(s, kind);
        return ESP_OK;
    }

    addon_lock();

    bool busy = s_rm_busy;

    s_rm_busy = true;
    addon_unlock();

    if (busy)
    {
        return ESP_ERR_INVALID_STATE;
    }

    addon_msg_t msg = { .kind = kind, .slot = slot };

    (void)xSemaphoreTake(s_rm_done, 0);     /* a give left unread */
    s_rm_pending = true;                /* addon_run yields between calls */

    if (xQueueSend(s_inbox, &msg, pdMS_TO_TICKS(ADDON_STOP_WAIT_MS)) != pdTRUE)
    {
        /* never queued: nothing will run, so busy is cleared here */
        addon_lock();
        s_rm_pending = false;
        s_rm_busy = false;
        addon_unlock();
        return ESP_FAIL;
    }

    /* queued: busy is cleared by addon_run when the message is done, also
       after this wait timed out (the next request is then told "busy") */
    return (xSemaphoreTake(s_rm_done, pdMS_TO_TICKS(2 * ADDON_STOP_WAIT_MS)) ==
            pdTRUE) ? ESP_OK : ESP_ERR_TIMEOUT;
}

esp_err_t addon_manager_remove(uint8_t slot)
{
    return retire(slot, ADDON_MSG_REMOVE);
}

esp_err_t addon_manager_disable(uint8_t slot)
{
    return retire(slot, ADDON_MSG_DISABLE);
}

/* 2026-12-29: one add-on restarted, see addon_restart.h */
esp_err_t addon_manager_restart(uint8_t slot)
{
    return retire(slot, ADDON_MSG_RESTART);
}

bool addon_manager_has_task(void)
{
    return s_task != NULL;
}

bool addon_manager_sleep_pending(void)
{
    return s_stop_pending;
}

bool addon_manager_busy(void)
{
    addon_lock();

    bool busy = s_rm_busy;

    addon_unlock();
    return busy;
}

/* ---- lifecycle ---------------------------------------------------------- */

esp_err_t addon_manager_init(void)
{
    static const log_descriptor_t LOG = { "addon_manager", ESP_LOG_INFO };

    if (s_inited)
    {
        return ESP_OK;
    }

    s_inited = true;
    s_folder = xSemaphoreCreateRecursiveMutexStatic(&s_folder_obj);
    (void)log_manager_register(&LOG);
    addon_declare_stopped_source();

    /* the manifests here, not at start: what an add-on offers (statuses,
       events, actions, values, settings) is registered before the settings
       apply pass, so rules and the LED table can name it. The firmware's
       own entries are in by now (ext_manager_init_late runs after every
       component's init), so what is free is known */
    addon_timers_init(&s_timers);
    s_n_slots = 0;

    if (addon_disable_register_settings() != ESP_OK)
    {
        ESP_LOGW(TAG, "the `addons` settings were not registered: "
                 "auto_disable_crashes stays at %d", ADDON_AUTO_DISABLE_DEFAULT);
    }

    addon_install_recover();            /* 2026-12-29: an install cut short */

    if (filesystem_list(ADDON_ROOT, on_entry, NULL) == ESP_OK)
    {
        for (size_t i = 0; i < s_n_slots; i++)
        {
            addon_read_manifest(&s_slots[i]);
        }
    }

    return addon_http_register();
}

esp_err_t addon_manager_start(void)
{
    if (s_task != NULL)
    {
        return ESP_OK;
    }

    if (addon_held_in_recovery())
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
    s_rm_done = xSemaphoreCreateBinaryStatic(&s_rm_obj);
    s_task = xTaskCreateStaticPinnedToCore(addon_task, ADDON_TASK_NAME,
                                           ADDON_TASK_STACK, NULL,
                                           ADDON_TASK_PRIO, s_stack, &s_tcb,
                                           ADDON_TASK_CORE);

    if (s_inbox == NULL || s_done == NULL || s_rm_done == NULL || s_task == NULL)
    {
        ESP_LOGE(TAG, "the addon_run task could not be created");
        return ESP_FAIL;
    }

    addon_ble_start_listening();        /* when an add-on holds a ble permission */
    addon_kv_sync_start(s_task, &s_halted); /* stores before a planned restart */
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

/* The engine is a pack of the base build: main calls nothing of it */
WICAN_EXTENSION(addon_manager, 1000,
                .init_late = addon_manager_init,
                .start_late = addon_manager_start,
                .stop = addon_manager_stop);
