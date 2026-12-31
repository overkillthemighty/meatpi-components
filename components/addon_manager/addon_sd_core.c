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
 * @file addon_sd_core.c
 * @brief PURE: the `sd` permission's rules (2026-12-18): the file name an
 *        add-on may use in its own folder, what a write is admitted for
 *        (size of a call, the card's room, the file count, the quota) and
 *        the bookkeeping of what its folder holds. Host-tested.
 */
#include "addon_manager_private.h"

#include <stdio.h>
#include <string.h>

bool addon_sd_name_ok(const char *name)
{
    if (name == NULL || name[0] == '\0' || name[0] == '.')
    {
        return false;
    }

    size_t n = 0;

    for (; name[n] != '\0'; n++)
    {
        char c = name[n];

        if (n >= ADDON_SD_NAME_MAX ||
            !((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
              (c >= '0' && c <= '9') || c == '.' || c == '_' || c == '-'))
        {
            return false;
        }
    }

    return !(n >= 4 && strcmp(name + n - 4, ".tmp") == 0);
}

const char *addon_sd_admit(const addon_sd_acct_t *a, uint32_t quota_kb,
                           bool exists, uint32_t old_size, uint32_t new_size,
                           size_t call_len, uint64_t card_free)
{
    if (call_len > ADDON_SD_CALL_MAX)
    {
        return ADDON_SD_TOO_BIG;
    }

    if (card_free < ADDON_SD_CARD_MIN_FREE)
    {
        return ADDON_SD_CARD_FULL;
    }

    if (!exists && a->files >= ADDON_SD_FILES_MAX)
    {
        return ADDON_SD_FILES;
    }

    uint64_t others = (a->used > old_size) ? a->used - old_size : 0;

    if (others + new_size > (uint64_t)quota_kb * 1024u)
    {
        return ADDON_SD_QUOTA;
    }

    return NULL;
}

void addon_sd_account_set(addon_sd_acct_t *a, bool existed, uint32_t old_size,
                          uint32_t new_size)
{
    uint32_t others = (a->used > old_size) ? a->used - old_size : 0;

    a->used = others + new_size;

    if (!existed && a->files < UINT8_MAX)
    {
        a->files++;
    }
}

void addon_sd_account_remove(addon_sd_acct_t *a, uint32_t old_size)
{
    a->used = (a->used > old_size) ? a->used - old_size : 0;

    if (a->files > 0)
    {
        a->files--;
    }
}

uint32_t addon_sd_free(const addon_sd_acct_t *a, uint32_t quota_kb)
{
    uint64_t quota = (uint64_t)quota_kb * 1024u;

    return (a->used >= quota) ? 0 : (uint32_t)(quota - a->used);
}

/* 2026-12-30: the folder an uninstall with settings=delete removes */
bool addon_sd_folder_path(const char *id, char *out, size_t cap)
{
    if (id == NULL || !addon_id_ok(id))
    {
        return false;
    }

    int n = snprintf(out, cap, "/sd/addons/%s", id);

    return n > 0 && (size_t)n < cap;
}
