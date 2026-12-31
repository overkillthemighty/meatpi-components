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
 * @file addon_sd.c
 * @brief An add-on's own folder on the SD card, /sd/addons/<id>/ (the
 *        `sd` permission, 2026-12-18): the operations behind the `sd`
 *        module (addon_bind_sd.c). The rules are addon_sd_core.c (pure).
 *
 * Every call opens what it needs, does its work and closes it: no handle
 * lives across calls, so a card taken out or a clock that steps cannot
 * leave a file open. Plain stdio on /sd: the card is not the internal
 * flash, so the addon_run task's PSRAM stack is fine (filesystem.h: /sd
 * calls need no internal stack). A replace goes through filesystem_write()
 * (temp file, fsync, rename). The time a call took is credited with
 * addon_vm_io(), so a slow card does not eat the CPU budget. The add-on's
 * usage is counted by listing its folder on first use after its start,
 * then tracked. A write is refused while the card has under 64 MB free,
 * so an add-on never crowds out the data logger or the tx log.
 */
#include "addon_manager_private.h"

#include <dirent.h>
#include <errno.h>
#include <stdio.h>
#include <string.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_attr.h"
#include "esp_timer.h"

#include "external_storage.h"
#include "filesystem.h"

#define SD_ROOT         "/sd/addons"
#define CARD_CHECK_MS   30000           /* the card's free space, cached      */

/* addon_run only: one call at a time */
static uint8_t s_buf[ADDON_SD_CALL_MAX] EXT_RAM_BSS_ATTR;
static addon_sd_entry_t s_list[ADDON_SD_FILES_MAX] EXT_RAM_BSS_ATTR;
static char s_dir[40] EXT_RAM_BSS_ATTR;
static char s_path[80] EXT_RAM_BSS_ATTR;
static char s_entry[320] EXT_RAM_BSS_ATTR;      /* a folder entry: 255-character names */
static uint64_t s_card_free EXT_RAM_BSS_ATTR;
static int64_t s_card_ms EXT_RAM_BSS_ATTR;

static bool is_tmp(const char *name)
{
    size_t n = strlen(name);

    return n >= 4 && strcmp(name + n - 4, ".tmp") == 0;
}

/* one call's end: the time it took is I/O, its reason (NULL: none) kept for
   sd.error() */
static const char *done(addon_slot_t *s, int64_t t0, const char *why)
{
    snprintf(s->sd_why, sizeof(s->sd_why), "%s", (why != NULL) ? why : "");
    addon_vm_io(esp_timer_get_time() - t0);
    return why;
}

static uint64_t card_free(void)
{
    int64_t now = esp_timer_get_time() / 1000;

    if (s_card_ms == 0 || now - s_card_ms >= CARD_CHECK_MS)
    {
        uint64_t total = 0;
        uint64_t used = 0;

        s_card_free = (filesystem_info("/sd", &total, &used) == ESP_OK &&
                       total >= used) ? total - used : 0;
        s_card_ms = (now != 0) ? now : 1;
    }

    return s_card_free;
}

/* the folder's files counted: a temp file left by a cut power is removed (a
   replace of that file starts again) */
static const char *scan(addon_slot_t *s)
{
    DIR *d = opendir(s_dir);

    s->sd.used = 0;
    s->sd.files = 0;

    if (d == NULL)
    {
        s->sd.scanned = (errno == ENOENT);      /* no folder yet: empty */
        return s->sd.scanned ? NULL : ADDON_SD_IO;
    }

    struct dirent *e;

    while ((e = readdir(d)) != NULL)
    {
        struct stat st;

        if (strcmp(e->d_name, ".") == 0 || strcmp(e->d_name, "..") == 0)
        {
            continue;
        }

        snprintf(s_entry, sizeof(s_entry), "%s/%s", s_dir, e->d_name);

        if (stat(s_entry, &st) != 0 || !S_ISREG(st.st_mode))
        {
            continue;
        }

        if (is_tmp(e->d_name) && unlink(s_entry) == 0)
        {
            rewinddir(d);
            s->sd.used = 0;
            s->sd.files = 0;
            continue;
        }

        s->sd.used += (uint32_t)st.st_size;

        if (s->sd.files < UINT8_MAX)
        {
            s->sd.files++;
        }
    }

    closedir(d);
    s->sd.scanned = true;
    return NULL;
}

/* the card is there, @p name is a file's name (NULL: none), the paths are
   made and the folder counted. NULL, or the reason */
static const char *ready(addon_slot_t *s, const char *name)
{
    if (name != NULL && !addon_sd_name_ok(name))
    {
        return ADDON_SD_NAME;
    }

    if (!external_storage_is_mounted())
    {
        s->sd.scanned = false;
        s_card_ms = 0;
        return ADDON_SD_NO_CARD;
    }

    snprintf(s_dir, sizeof(s_dir), SD_ROOT "/%s", s->man.id);

    const char *why = s->sd.scanned ? NULL : scan(s);   /* uses s_entry */

    snprintf(s_path, sizeof(s_path), "%s/%s", s_dir, (name != NULL) ? name : "");
    return why;
}

/* the file s_path: whether it is there and its size. NULL, or the reason */
static const char *probe(bool *exists, uint32_t *size)
{
    struct stat st;

    *exists = false;
    *size = 0;

    if (stat(s_path, &st) != 0)
    {
        return (errno == ENOENT) ? NULL : ADDON_SD_IO;
    }

    *exists = S_ISREG(st.st_mode);
    *size = (uint32_t)st.st_size;
    return *exists ? NULL : ADDON_SD_IO;
}

static const char *make_folder(void)
{
    if ((mkdir(SD_ROOT, 0775) != 0 && errno != EEXIST) ||
        (mkdir(s_dir, 0775) != 0 && errno != EEXIST))
    {
        return ADDON_SD_IO;
    }

    return NULL;
}

/* @p len bytes at the end of s_path; a short write may leave bytes behind,
   so the folder is counted again next time */
static const char *put_append(addon_slot_t *s, const uint8_t *data, size_t len)
{
    FILE *f = fopen(s_path, "ab");

    if (f == NULL)
    {
        return ADDON_SD_IO;
    }

    bool ok = fwrite(data, 1, len, f) == len;
    int err = errno;

    ok = (fclose(f) == 0) && ok;

    if (!ok)
    {
        s->sd.scanned = false;
        return (err == ENOSPC) ? ADDON_SD_CARD_FULL : ADDON_SD_IO;
    }

    return NULL;
}

const char *addon_sd_append(addon_slot_t *s, const char *name,
                            const uint8_t *data, size_t len)
{
    int64_t t0 = esp_timer_get_time();
    bool exists = false;
    uint32_t old = 0;
    const char *why = ready(s, name);

    if (why == NULL)
    {
        why = probe(&exists, &old);
    }

    if (why == NULL)
    {
        why = addon_sd_admit(&s->sd, s->man.sd_kb, exists, old,
                             old + (uint32_t)len, len, card_free());
    }

    if (why == NULL)
    {
        why = make_folder();
    }

    if (why == NULL)
    {
        why = put_append(s, data, len);
    }

    if (why == NULL)
    {
        addon_sd_account_set(&s->sd, exists, old, old + (uint32_t)len);
    }

    return done(s, t0, why);
}

const char *addon_sd_write(addon_slot_t *s, const char *name,
                           const uint8_t *data, size_t len)
{
    int64_t t0 = esp_timer_get_time();
    bool exists = false;
    uint32_t old = 0;
    const char *why = ready(s, name);

    if (why == NULL)
    {
        why = probe(&exists, &old);
    }

    if (why == NULL)
    {
        why = addon_sd_admit(&s->sd, s->man.sd_kb, exists, old, (uint32_t)len,
                             len, card_free());
    }

    if (why == NULL)
    {
        /* creates the folder, writes <name>.tmp, fsync, renames over */
        esp_err_t err = filesystem_write(s_path, data, len);

        if (err == ESP_OK)
        {
            addon_sd_account_set(&s->sd, exists, old, (uint32_t)len);
        }
        else
        {
            s->sd.scanned = false;      /* counted again */
            why = (err == ESP_ERR_INVALID_STATE) ? ADDON_SD_NO_CARD
                                                 : ADDON_SD_IO;
        }
    }

    return done(s, t0, why);
}

/* up to @p len bytes of s_path from @p off into s_buf */
static const char *get_bytes(uint32_t off, uint32_t len, size_t *n)
{
    FILE *f = fopen(s_path, "rb");

    if (f == NULL)
    {
        return ADDON_SD_IO;
    }

    if (fseek(f, (long)off, SEEK_SET) != 0)
    {
        fclose(f);
        return ADDON_SD_IO;
    }

    *n = fread(s_buf, 1, (len > ADDON_SD_CALL_MAX) ? ADDON_SD_CALL_MAX : len, f);

    bool bad = ferror(f) != 0;

    fclose(f);
    return bad ? ADDON_SD_IO : NULL;
}

const char *addon_sd_read(addon_slot_t *s, const char *name, uint32_t off,
                          uint32_t len, const uint8_t **data, size_t *n)
{
    int64_t t0 = esp_timer_get_time();
    bool exists = false;
    uint32_t size = 0;
    const char *why = ready(s, name);

    *data = s_buf;
    *n = 0;

    if (why == NULL)
    {
        why = probe(&exists, &size);
    }

    if (why == NULL && !exists)
    {
        why = ADDON_SD_NOT_FOUND;
    }

    if (why == NULL && off < size)      /* from the end on: no bytes */
    {
        why = get_bytes(off, len, n);
    }

    return done(s, t0, why);
}

const char *addon_sd_size(addon_slot_t *s, const char *name, uint32_t *size)
{
    int64_t t0 = esp_timer_get_time();
    bool exists = false;
    const char *why = ready(s, name);

    *size = 0;

    if (why == NULL)
    {
        why = probe(&exists, size);
    }

    if (why == NULL && !exists)
    {
        why = ADDON_SD_NOT_FOUND;
    }

    return done(s, t0, why);
}

const char *addon_sd_remove(addon_slot_t *s, const char *name)
{
    int64_t t0 = esp_timer_get_time();
    bool exists = false;
    uint32_t size = 0;
    const char *why = ready(s, name);

    if (why == NULL)
    {
        why = probe(&exists, &size);
    }

    if (why == NULL && !exists)
    {
        why = ADDON_SD_NOT_FOUND;
    }

    if (why == NULL && unlink(s_path) != 0)
    {
        why = ADDON_SD_IO;
    }

    if (why == NULL)
    {
        addon_sd_account_remove(&s->sd, size);
    }

    return done(s, t0, why);
}

/* the add-on's files into s_list, at most 32 */
static void list_folder(DIR *d, size_t *n)
{
    struct dirent *e = readdir(d);

    while (e != NULL && *n < ADDON_SD_FILES_MAX)
    {
        struct stat st;

        snprintf(s_entry, sizeof(s_entry), "%s/%s", s_dir, e->d_name);

        if (addon_sd_name_ok(e->d_name) && stat(s_entry, &st) == 0 &&
            S_ISREG(st.st_mode))
        {
            strlcpy(s_list[*n].name, e->d_name, sizeof(s_list[*n].name));
            s_list[*n].size = (uint32_t)st.st_size;
            (*n)++;
        }

        e = readdir(d);
    }
}

const char *addon_sd_list(addon_slot_t *s, const addon_sd_entry_t **out,
                          size_t *n)
{
    int64_t t0 = esp_timer_get_time();
    const char *why = ready(s, NULL);

    *out = s_list;
    *n = 0;

    if (why == NULL)
    {
        DIR *d = opendir(s_dir);

        if (d != NULL)
        {
            list_folder(d, n);
            closedir(d);
        }
        else if (errno != ENOENT)       /* no folder yet: an empty list */
        {
            why = ADDON_SD_IO;
        }
    }

    return done(s, t0, why);
}

const char *addon_sd_free_bytes(addon_slot_t *s, uint32_t *out)
{
    int64_t t0 = esp_timer_get_time();
    const char *why = ready(s, NULL);

    *out = (why == NULL) ? addon_sd_free(&s->sd, s->man.sd_kb) : 0;
    return done(s, t0, why);
}

/* 2026-12-30: an uninstall with settings=delete removes the folder too (a
   later add-on of the same id with the `sd` permission would read it and
   start with its quota used); the add-on is stopped, no call is in
   flight. */
esp_err_t addon_sd_drop_folder(const char *id, uint32_t *files)
{
    char dir[40];

    *files = 0;

    if (!addon_sd_folder_path(id, dir, sizeof(dir)))
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (!external_storage_is_mounted())
    {
        return ESP_ERR_INVALID_STATE;
    }

    return filesystem_delete_tree(dir, files);
}
