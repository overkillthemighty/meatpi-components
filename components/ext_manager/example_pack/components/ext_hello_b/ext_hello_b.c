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
 * @file ext_hello_b.c
 * @brief Example pack: one log line in each boot phase. Order 100, so
 *        ext_hello_b (100) runs before ext_hello_a (200) whatever the
 *        link order.
 */
#include "esp_log.h"

#include "ext_manager.h"

static const char *TAG = "ext_hello_b";

static esp_err_t hello_init(void)
{
    ESP_LOGI(TAG, "init");
    return ESP_OK;
}

static esp_err_t hello_init_late(void)
{
    ESP_LOGI(TAG, "init_late");
    return ESP_OK;
}

static esp_err_t hello_start(void)
{
    ESP_LOGI(TAG, "start");
    return ESP_OK;
}

static esp_err_t hello_start_late(void)
{
    ESP_LOGI(TAG, "start_late");
    return ESP_OK;
}

static esp_err_t hello_stop(void)
{
    ESP_LOGI(TAG, "stop");
    return ESP_OK;
}

WICAN_EXTENSION(ext_hello_b, 100,
                .init = hello_init,
                .init_late = hello_init_late,
                .start = hello_start,
                .start_late = hello_start_late,
                .stop = hello_stop);
