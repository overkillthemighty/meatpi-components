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
 * @file filesystem_rename.c
 * @brief filesystem_rename() (2026-12-29): one rename() under the
 *        component's lock, on the internal-stack worker when the caller's
 *        stack is in PSRAM. Used by the add-on install's folder swap.
 */
#include "filesystem.h"

#include <errno.h>
#include <stdio.h>

#include "filesystem_private.h"

typedef struct
{
    const char *from;
    const char *to;
} rename_args_t;

static esp_err_t rename_job(void *p)
{
    rename_args_t *a = p;

    return filesystem_rename(a->from, a->to);
}

esp_err_t filesystem_rename(const char *from, const char *to)
{
    fs_backend_t b_from;
    fs_backend_t b_to;
    char         parent[FS_PATH_MAX];
    esp_err_t    err = fs_check_path(from, &b_from);

    if (err == ESP_OK)
    {
        err = fs_check_path(to, &b_to);
    }

    if (err != ESP_OK)
    {
        return err;
    }

    /* a backend's root is never moved, and nothing moves between backends */
    if (b_from != b_to ||
        fs_path_parent(from, parent, sizeof(parent)) != ESP_OK ||
        fs_path_parent(to, parent, sizeof(parent)) != ESP_OK)
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (b_from == FS_BACKEND_INTERNAL && !fs_on_internal_stack())
    {
        rename_args_t a = { .from = from, .to = to };

        return fs_run_internal(rename_job, &a);
    }

    fs_lock();

    int rc = rename(from, to);
    int e = errno;

    fs_unlock();
    return (rc == 0) ? ESP_OK : fs_errno_to_esp(e);
}
