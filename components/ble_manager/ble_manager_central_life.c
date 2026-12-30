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
 * @file ble_manager_central_life.c
 * @brief The central's end (2026-12-30): the owner's barrier
 *        (ble_manager_central_end_owner), the links held, and what the
 *        stack's lifetime does to the links: Bluetooth stopping ends each one
 *        with the cause "bluetooth_off" and a host reset, which takes them
 *        without an event, says the same. Part of ble_manager_central.c, which
 *        has the table and the calls.
 */
#include <string.h>

#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "host/ble_hs.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

#define LINK(i) blm_cen_link_at((uint8_t)(i))

static const char *TAG = "ble_manager";

static void force_links(uint8_t status)
{
    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_link_t *l = LINK(i);
        ble_manager_cev_t ev = { 0 };
        uint8_t st;
        uint16_t conn;

        blm_cen_lock();
        st = l->state;
        conn = l->conn;

        if (st != BLM_CL_FREE)
        {
            l->ending = true;
        }

        blm_cen_unlock();

        if (st == BLM_CL_FREE)
        {
            continue;
        }

        if (st == BLM_CL_UP)
        {
            blm_cen_gatt_fail_all(l, status);
            ev.kind = BLE_MANAGER_CEV_DOWN;
        }
        else
        {
            ev.kind = BLE_MANAGER_CEV_FAILED;
        }

        ev.status = status;
        ev.reason = BLM_CEN_REASON_LOCAL;

        if (conn != BLE_HS_CONN_HANDLE_NONE)
        {
            (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
        }

        ESP_LOGI(TAG, "central link %u ended: Bluetooth stopped or reset", (unsigned)(i + 1));
        blm_cen_emit_free(l, &ev);
    }

    blm_scan_resume();
}

static bool links_free(const char *owner)
{
    bool free_all = true;

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE &&
            (owner == NULL || strcmp(LINK(i)->owner, owner) == 0))
        {
            free_all = false;
        }
    }

    blm_cen_unlock();
    return free_all;
}

/* the links end and the slots free, or 2 s pass (never on the host task) */
static void wait_free(const char *owner)
{
    for (int ms = 0; ms < 2000 && !links_free(owner); ms += 10)
    {
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

void ble_manager_central_end_owner(const char *owner)
{
    if (owner == NULL || owner[0] == '\0')
    {
        return;
    }

    if (blm_gatt_on_host_task())
    {
        ESP_LOGE(TAG, "ble_manager_central_end_owner() on the host task: refused");
        return;
    }

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE && strcmp(LINK(i)->owner, owner) == 0)
        {
            LINK(i)->cb = NULL;           /* nothing more for the owner */
            LINK(i)->ending = true;
        }
    }

    blm_cen_unlock();

    /* the barrier: a callback in flight finishes (it only copies and wakes) */
    for (int ms = 0; blm_cen_in_cb() != 0; ms++)
    {
        vTaskDelay(1);

        if (ms > 0 && (ms % (1000 / portTICK_PERIOD_MS)) == 0)
        {
            ESP_LOGW(TAG, "a central event callback has run for %d s: waiting",
                     ms * (int)portTICK_PERIOD_MS / 1000);
        }
    }

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE && strcmp(LINK(i)->owner, owner) == 0)
        {
            (void)blm_cen_end_link(LINK(i));
        }
    }

    wait_free(owner);

    if (!links_free(owner))
    {
        ESP_LOGW(TAG, "central links of %s did not end in 2 s: forced", owner);
        force_links(BLE_MANAGER_CERR_DISCONNECTED);
    }
}

size_t ble_manager_central_links(const char *owner)
{
    size_t n = 0;

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        if (LINK(i)->state != BLM_CL_FREE &&
            (owner == NULL || strcmp(LINK(i)->owner, owner) == 0))
        {
            n++;
        }
    }

    blm_cen_unlock();
    return n;
}

/* ---- the stack's lifetime --------------------------------------------------------------- */

void blm_central_stack_up(void)
{
    blm_cen_set_stopping(false);
    blm_cen_kick_enable(true);
}

/* before the host stops: every link is ended (DOWN with the cause
   "bluetooth_off" is delivered), the slots are free when it returns */
void blm_central_stack_down(void)
{
    blm_cen_set_stopping(true);
    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
    {
        blm_cen_link_t *l = LINK(i);

        if (l->state != BLM_CL_FREE && l->cause == 0)
        {
            l->cause = BLE_MANAGER_CERR_BT_OFF;
        }
    }

    blm_cen_unlock();

    if (links_free(NULL))
    {
        blm_cen_kick_enable(false);
        return;
    }

    if (!blm_gatt_on_host_task())
    {
        for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX; i++)
        {
            (void)blm_cen_end_link(LINK(i));
        }

        wait_free(NULL);
    }

    if (!links_free(NULL))
    {
        force_links(BLE_MANAGER_CERR_BT_OFF);
    }

    blm_cen_kick_enable(false);
}

/* the host task: the host was reset, every link is gone without an event */
void blm_central_host_reset(void)
{
    force_links(BLE_MANAGER_CERR_BT_OFF);
}

size_t blm_central_snapshot(blm_central_info_t *out, size_t max)
{
    size_t n = 0;
    uint32_t now = blm_cen_now_ms();

    blm_cen_lock();

    for (size_t i = 0; i < BLE_MANAGER_CENTRAL_MAX && n < max; i++)
    {
        const blm_cen_link_t *l = LINK(i);

        if (l->state == BLM_CL_FREE)
        {
            continue;
        }

        out[n].link = (uint8_t)(i + 1);
        strlcpy(out[n].owner, l->owner, sizeof(out[n].owner));
        out[n].addr_type = l->peer.addr_type;
        out[n].mtu = l->state == BLM_CL_UP ? l->mtu : 0;
        out[n].up_s = l->state == BLM_CL_UP ? (now - l->up_ms) / 1000 : 0;
        out[n].notify_dropped = l->notify_dropped;
        n++;
    }

    blm_cen_unlock();
    return n;
}
