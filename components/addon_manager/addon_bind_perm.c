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
 * @file addon_bind_perm.c
 * @brief The bindings a permission grants, registered in a VM only when
 *        its manifest grants them (default deny: without the permission
 *        the name is not there, and calling it raises), and the store's
 *        file.
 *
 *   values.read   value(name) -> number | text | nil
 *                 value_age(name) -> seconds | nil
 *   store         store.get(k) -> value | nil, store.set(k, v) -> bool,
 *                 store.remove(k) -> bool, store.keys() -> list
 *   serial        the serial module (addon_bind_serial.c)
 *   logger        the logger module (addon_bind_logger.c)
 *   sd            the sd module (addon_bind_sd.c)
 *
 * value() reads what a template reads (event_manager_value_read()): a
 * provider's cache, never another VM. Another add-on's values are not
 * readable (`<other id>.` gives nil). The store is the add-on's own
 * /data/addons/<id>/kv.json, kept in PSRAM while it runs and written at
 * most once per 10 s, and when it stops.
 */
#include "addon_manager_private.h"
#include "addon_ble.h"
#include "addon_lib.h"
#include "addon_publish.h"
#include "addon_disable.h"
#include "addon_usb.h"

#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_log.h"

#include "berry.h"
#include "event_manager.h"
#include "filesystem.h"

static const char *TAG = "addon_manager";

/* addon_run only: one binding at a time */
static char s_next[ADDON_STORE_MAX] EXT_RAM_BSS_ATTR;
static char s_path[64] EXT_RAM_BSS_ATTR;

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/* ---- values.read ------------------------------------------------------- */

/* nil for another add-on's value: isolation (no add-on reads another's
   values, settings, store or VM) */
static bool readable(const addon_slot_t *self, const char *name)
{
    for (size_t i = 0; i < addon_slot_count(); i++)
    {
        const addon_slot_t *o = addon_slot((uint8_t)i);

        if (o != self && addon_name_in_space(name, o->man.id))
        {
            return false;
        }
    }

    return true;
}

static bool read_value(bvm *vm, const char *usage, char *text, size_t len,
                       uint32_t *age_ms)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", usage);
    }

    const char *name = be_tostring(vm, 1);

    return readable(s, name) &&
           event_manager_value_read(name, text, len, age_ms) == ESP_OK;
}

static int b_value(bvm *vm)
{
    char text[ADDON_READ_LEN];
    int64_t i;
    double f;

    if (!read_value(vm, "value(name)", text, sizeof(text), NULL))
    {
        be_return_nil(vm);
    }

    switch (addon_text_number(text, &i, &f))
    {
        case ADDON_TEXT_INT:  be_pushint(vm, (bint)i); break;
        case ADDON_TEXT_REAL: be_pushreal(vm, (breal)f); break;
        default:              be_pushstring(vm, text); break;
    }

    be_return(vm);
}

static int b_value_age(bvm *vm)
{
    char text[ADDON_READ_LEN];
    uint32_t age = EM_VALUE_AGE_UNKNOWN;

    if (!read_value(vm, "value_age(name)", text, sizeof(text), &age) ||
        age == EM_VALUE_AGE_UNKNOWN)
    {
        be_return_nil(vm);
    }

    be_pushreal(vm, (breal)age / 1000.0f);
    be_return(vm);
}

/* ---- store -------------------------------------------------------------- */

static const char *key_arg(bvm *vm, const char *usage)
{
    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", usage);
    }

    return be_tostring(vm, 1);
}

static void push_sval(bvm *vm, const addon_sval_t *v)
{
    switch (v->type)
    {
        case ADDON_SV_INT:  be_pushint(vm, (bint)v->i); break;
        case ADDON_SV_REAL: be_pushreal(vm, (breal)v->f); break;
        case ADDON_SV_BOOL: be_pushbool(vm, v->b); break;
        default:            be_pushstring(vm, v->s); break;
    }
}

static int s_get(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *key = key_arg(vm, "store.get(key)");
    addon_sval_t v;

    if (s->kv == NULL || addon_store_get(s->kv, s->kv_len, key, &v) != ESP_OK)
    {
        be_return_nil(vm);
    }

    push_sval(vm, &v);
    be_return(vm);
}

/* the store's new text, from s_next, made the add-on's */
static void take_next(addon_slot_t *s, size_t len)
{
    /* 2026-12-30: the same text again is no change, and no write */
    if (len == s->kv_len && memcmp(s->kv, s_next, len) == 0)
    {
        return;
    }

    memcpy(s->kv, s_next, len);
    s->kv_len = len;
    s->kv_dirty = true;                 /* written by addon_run, coalesced */
}

static int s_set(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *key = key_arg(vm, "store.set(key, value)");
    addon_sval_t v;
    size_t len = 0;

    memset(&v, 0, sizeof(v));

    if (be_top(vm) < 2)
    {
        be_raise(vm, "type_error", "store.set(key, value)");
    }
    else if (be_isint(vm, 2))
    {
        v.type = ADDON_SV_INT;
        v.i = (int64_t)be_toint(vm, 2);
    }
    else if (be_isreal(vm, 2))
    {
        v.type = ADDON_SV_REAL;
        v.f = (double)be_toreal(vm, 2);
    }
    else if (be_isbool(vm, 2))
    {
        v.type = ADDON_SV_BOOL;
        v.b = be_tobool(vm, 2);
    }
    else if (be_isstring(vm, 2))
    {
        size_t n = (size_t)be_strlen(vm, 2);

        v.type = ADDON_SV_STR;

        if (!addon_store_text_ok(be_tostring(vm, 2), n))
        {
            addon_warn(s, "store.set: %s: a text is 255 bytes at most, no control "
                       "character but tab and newlines", key);
            be_pushbool(vm, false);
            be_return(vm);
        }

        memcpy(v.s, be_tostring(vm, 2), n);
    }
    else
    {
        be_raise(vm, "type_error", "store.set: a value is a number, a bool or a "
                 "text");
    }

    esp_err_t e = (s->kv == NULL) ? ESP_ERR_INVALID_STATE
                : addon_store_set(s->kv, s->kv_len, key, &v, s_next,
                                  sizeof(s_next), &len);

    if (e != ESP_OK)
    {
        addon_warn(s, "store.set: %s refused: %s", key,
                   (e == ESP_ERR_INVALID_SIZE) ? "kv.json would pass 4 KB"
                   : (e == ESP_ERR_NO_MEM) ? "64 keys at most"
                   : (e == ESP_ERR_INVALID_ARG) ? "a key is 1 to 31 of A-Z a-z "
                                                  "0-9 _ - . :"
                   : "the store did not open");
        be_pushbool(vm, false);
        be_return(vm);
    }

    take_next(s, len);
    be_pushbool(vm, true);
    be_return(vm);
}

static int s_remove(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    const char *key = key_arg(vm, "store.remove(key)");
    addon_sval_t v;
    size_t len = 0;

    if (s->kv == NULL || addon_store_get(s->kv, s->kv_len, key, &v) != ESP_OK ||
        addon_store_remove(s->kv, s->kv_len, key, s_next, sizeof(s_next),
                           &len) != ESP_OK)
    {
        be_pushbool(vm, false);
        be_return(vm);
    }

    take_next(s, len);
    be_pushbool(vm, true);
    be_return(vm);
}

static int s_keys(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    char key[ADDON_STORE_KEY_LEN];

    be_newobject(vm, "list");

    for (size_t i = 0; s->kv != NULL && addon_store_key_at(s->kv, s->kv_len, i, key);
         i++)
    {
        be_pushstring(vm, key);
        be_data_push(vm, -2);
        be_pop(vm, 1);
    }

    be_pop(vm, 1);
    be_return(vm);
}

static void member(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setmember(vm, -2, name);
    be_pop(vm, 1);
}

void addon_bind_perm_register(bvm *vm, const addon_perms_t *p)
{
    if ((p->bits & ADDON_PERM_VALUES_READ) != 0)
    {
        be_regfunc(vm, "value", b_value);
        be_regfunc(vm, "value_age", b_value_age);
    }

    if ((p->bits & ADDON_PERM_STORE) != 0)
    {
        be_newmodule(vm);
        be_setname(vm, -1, "store");
        member(vm, "get", s_get);
        member(vm, "set", s_set);
        member(vm, "remove", s_remove);
        member(vm, "keys", s_keys);
        be_setglobal(vm, "store");
        be_pop(vm, 1);
    }

    if ((p->bits & ADDON_PERM_SERIAL) != 0)
    {
        addon_bind_serial_register(vm);     /* addon_bind_serial.c */
    }

    if ((p->bits & ADDON_PERM_LOGGER) != 0)
    {
        addon_bind_logger_register(vm);     /* addon_bind_logger.c */
    }

    if ((p->bits & ADDON_PERM_SD) != 0)
    {
        addon_bind_sd_register(vm);         /* addon_bind_sd.c */
    }

    if (addon_perm_ble_state_ok(p))
    {
        addon_bind_ble_register(vm);        /* addon_bind_ble.c */
    }

    if ((p->bits & ADDON_PERM_USB_INFO) != 0)
    {
        addon_bind_usb_register(vm);        /* addon_bind_usb.c (2026-12-31) */
    }

    if ((p->bits & ADDON_PERM_PUBLISH) != 0)
    {
        addon_bind_publish_register(vm);    /* addon_bind_publish.c */
    }

    /* events.read and secrets: accepted names, no binding yet */
}

/* ---- the store's file ---------------------------------------------------- */

static const char *kv_path(const addon_slot_t *s)
{
    snprintf(s_path, sizeof(s_path), ADDON_ROOT "/%s/kv.json", s->dir);
    return s_path;
}

void addon_kv_open(addon_slot_t *s)
{
    size_t size = 0;
    size_t len = 0;

    if ((s->man.perms.bits & ADDON_PERM_STORE) == 0)
    {
        return;
    }

    if (s->kv == NULL)
    {
        s->kv = heap_caps_malloc(ADDON_STORE_MAX, MALLOC_CAP_SPIRAM);
    }

    if (s->kv == NULL)
    {
        ESP_LOGW(TAG, "%s: no PSRAM for its store: store.set() answers false",
                 s->man.id);
        return;
    }

    memcpy(s->kv, "{}", 2);
    s->kv_len = 2;
    s->kv_dirty = false;

    esp_err_t err = filesystem_size(kv_path(s), &size);

    if (err == ESP_ERR_NOT_FOUND)
    {
        return;                         /* a new store */
    }

    if (err != ESP_OK || size > ADDON_STORE_MAX ||
        filesystem_read(kv_path(s), s_next, sizeof(s_next), &len) != ESP_OK ||
        addon_store_load(s_next, len, s->kv, ADDON_STORE_MAX, &s->kv_len) != ESP_OK)
    {
        /* kept as it is until the add-on sets something */
        memcpy(s->kv, "{}", 2);
        s->kv_len = 2;
        ESP_LOGW(TAG, "%s: kv.json is not a store of 4 KB at most: it starts "
                 "empty", s->man.id);
    }
}

void addon_kv_flush(addon_slot_t *s, bool force)
{
    int64_t now = addon_now_ms();

    if (s->kv == NULL || !s->kv_dirty ||
        (!force && s->kv_written_ms != 0 &&
         now - s->kv_written_ms < ADDON_STORE_EVERY_MS))
    {
        return;
    }

    /* atomic: a power cut leaves the old file or the new one */
    /* 2026-12-29: not while an install or uninstall works in the folder */
    addon_folder_lock();

    bool here = addon_folder_has_manifest(s);
    esp_err_t err = here ? filesystem_write(kv_path(s), s->kv, s->kv_len)
                         : ESP_FAIL;

    addon_folder_unlock();

    s->kv_written_ms = (now != 0) ? now : 1;

    if (!here)
    {
        return;                         /* the W line is written once */
    }

    if (err == ESP_OK)
    {
        s->kv_dirty = false;
    }
    else
    {
        ESP_LOGW(TAG, "%s: kv.json not written (%s): tried again in 60 s",
                 s->man.id, esp_err_to_name(err));
    }
}

void addon_kv_close(addon_slot_t *s)
{
    addon_kv_flush(s, true);
    heap_caps_free(s->kv);
    s->kv = NULL;
    s->kv_len = 0;
    s->kv_dirty = false;
}
