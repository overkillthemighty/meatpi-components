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
 * @file addon_bind_lib.c
 * @brief The always-allowed helpers as bindings (the pure parts are
 *        addon_lib.c; the wire module is addon_bind_wire.c, the crypto module
 *        addon_bind_crypto.c, registered from here). None blocks,
 *        none allocates C memory a raise could skip: every buffer is the
 *        task's (PSRAM) stack or a Berry object charged to the add-on.
 *
 *   random_u32() -> int              the hardware RNG (CSPRNG with RF on)
 *   random_bytes(n) -> bytes         n from 0 to 256
 *   clock() -> {epoch, valid}        the wall clock, and whether it was set
 *   memory() -> {internal_free, internal_min_free, internal_largest,
 *                psram_free, psram_min_free}   the heap, bytes
 *   crc(kind, data [, init]) -> int  ccitt16, modbus16, crc32; 4 KB a call
 *   sha256(data) -> bytes(32)        4 KB a call
 *   hmac_sha256(key, data) -> bytes(32)
 *   ct_equal(a, b) -> bool           constant time (for equal lengths)
 *   audit(what [, detail]) -> bool   a security_log record, class addon
 *   load(file) -> its value          runs a .be file of its own folder
 */
#include "addon_manager_private.h"
#include "addon_crypto.h"
#include "addon_disable.h"
#include "addon_lib.h"
#include "addon_wca.h"

#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_heap_caps.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "psa/crypto.h"

#include "berry.h"
#include "filesystem.h"
#include "rtc_manager.h"
#include "security_log.h"

#define SHA256_LEN   32
#define SHA256_BLOCK 64

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/* argument @p i as bytes: a bytes object or a text, 4 KB at most */
static const uint8_t *data_arg(bvm *vm, int i, size_t *len, const char *fn)
{
    const uint8_t *p = NULL;

    if (be_top(vm) >= i && be_isbytes(vm, i))
    {
        p = be_tobytes(vm, i, len);
    }
    else if (be_top(vm) >= i && be_isstring(vm, i))
    {
        p = (const uint8_t *)be_tostring(vm, i);
        *len = (size_t)be_strlen(vm, i);
    }

    if (p == NULL)
    {
        be_raise(vm, "type_error", fn);
    }

    if (*len > ADDON_CRC_MAX)
    {
        be_raise(vm, "value_error", "4096 bytes a call at most");
    }

    return p;
}

static int b_random_u32(bvm *vm)
{
    be_pushint(vm, (bint)esp_random());
    be_return(vm);
}

static int b_random_bytes(bvm *vm)
{
    uint8_t buf[ADDON_RANDOM_MAX];

    if (be_top(vm) < 1 || !be_isint(vm, 1))
    {
        be_raise(vm, "type_error", "random_bytes(n)");
    }

    bint n = be_toint(vm, 1);

    if (n < 0 || n > ADDON_RANDOM_MAX)
    {
        be_raise(vm, "value_error", "random_bytes: n is 0 to 256");
    }

    esp_fill_random(buf, (size_t)n);
    be_pushbytes(vm, buf, (size_t)n);
    memset(buf, 0, sizeof(buf));
    be_return(vm);
}

static int b_clock(bvm *vm)
{
    time_t now = time(NULL);
    bool valid = rtc_manager_time_valid();

    be_newobject(vm, "map");
    be_pushstring(vm, "epoch");
    be_pushint(vm, (bint)now);
    be_data_insert(vm, -3);
    be_pop(vm, 2);
    be_pushstring(vm, "valid");
    be_pushbool(vm, valid);
    be_data_insert(vm, -3);
    be_pop(vm, 3);                      /* the instance is left */
    be_return(vm);
}

/* one entry of memory()'s map: the map is below the key and the value */
static void put_size(bvm *vm, const char *key, size_t v)
{
    be_pushstring(vm, key);
    be_pushint(vm, (bint)v);
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

/* 2026-12-18: the heap as the firmware sees it, bytes; a read, no cost */
static int b_memory(bvm *vm)
{
    be_newobject(vm, "map");            /* the instance, then its .p */
    put_size(vm, "internal_free", heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    put_size(vm, "internal_min_free",
             heap_caps_get_minimum_free_size(MALLOC_CAP_INTERNAL));
    put_size(vm, "internal_largest",
             heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL));
    put_size(vm, "psram_free", heap_caps_get_free_size(MALLOC_CAP_SPIRAM));
    put_size(vm, "psram_min_free",
             heap_caps_get_minimum_free_size(MALLOC_CAP_SPIRAM));
    be_pop(vm, 1);                      /* the instance is left */
    be_return(vm);
}

static int b_crc(bvm *vm)
{
    if (be_top(vm) < 2 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "crc(kind, data [, init])");
    }

    addon_crc_kind_t kind = addon_crc_kind(be_tostring(vm, 1));

    if (kind == ADDON_CRC_UNKNOWN)
    {
        be_raise(vm, "value_error", "crc: kind is ccitt16, modbus16 or crc32");
    }

    size_t len = 0;
    const uint8_t *d = data_arg(vm, 2, &len, "crc(kind, data [, init])");
    uint32_t init = addon_crc_init(kind);

    if (be_top(vm) >= 3 && !be_isnil(vm, 3))
    {
        if (!be_isint(vm, 3))
        {
            be_raise(vm, "type_error", "crc: init is an int");
        }

        bint v = be_toint(vm, 3);
        bint top = (kind == ADDON_CRC_CRC32) ? (bint)0xFFFFFFFFLL
                                             : (bint)0xFFFF;

        if (v < 0 || v > top)
        {
            be_raise(vm, "value_error", (kind == ADDON_CRC_CRC32)
                     ? "crc: init is 0 to 0xFFFFFFFF"
                     : "crc: init is 0 to 0xFFFF");
        }

        init = (uint32_t)v;
    }

    be_pushint(vm, (bint)addon_crc(kind, d, len, init));
    be_return(vm);
}

/* ---- SHA-256 and HMAC-SHA-256 through PSA (no key store: HMAC is built
 *      on the hash, so nothing is allocated) ----------------------------- */

static bool sha256_parts(const uint8_t *a, size_t alen, const uint8_t *b,
                         size_t blen, uint8_t out[SHA256_LEN])
{
    psa_hash_operation_t op = psa_hash_operation_init();
    size_t n = 0;
    bool ok = psa_crypto_init() == PSA_SUCCESS &&
              psa_hash_setup(&op, PSA_ALG_SHA_256) == PSA_SUCCESS &&
              psa_hash_update(&op, a, alen) == PSA_SUCCESS &&
              (blen == 0 || psa_hash_update(&op, b, blen) == PSA_SUCCESS) &&
              psa_hash_finish(&op, out, SHA256_LEN, &n) == PSA_SUCCESS &&
              n == SHA256_LEN;

    if (!ok)
    {
        (void)psa_hash_abort(&op);
    }

    return ok;
}

static int b_sha256(bvm *vm)
{
    uint8_t md[SHA256_LEN];
    size_t len = 0;
    const uint8_t *d = data_arg(vm, 1, &len, "sha256(data)");

    if (!sha256_parts(d, len, NULL, 0, md))
    {
        be_raise(vm, "internal_error", "sha256 failed");
    }

    be_pushbytes(vm, md, sizeof(md));
    be_return(vm);
}

/* RFC 2104: H((K ^ opad) || H((K ^ ipad) || m)), K hashed when longer
   than a block */
static bool hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *m,
                        size_t mlen, uint8_t out[SHA256_LEN])
{
    uint8_t k[SHA256_BLOCK] = { 0 };
    uint8_t pad[SHA256_BLOCK];
    uint8_t inner[SHA256_LEN];
    bool ok = true;

    if (klen > SHA256_BLOCK)
    {
        ok = sha256_parts(key, klen, NULL, 0, k);
    }
    else if (klen > 0)
    {
        memcpy(k, key, klen);
    }

    for (size_t i = 0; i < SHA256_BLOCK; i++)
    {
        pad[i] = k[i] ^ 0x36;
    }

    ok = ok && sha256_parts(pad, sizeof(pad), m, mlen, inner);

    for (size_t i = 0; i < SHA256_BLOCK; i++)
    {
        pad[i] = k[i] ^ 0x5c;
    }

    ok = ok && sha256_parts(pad, sizeof(pad), inner, sizeof(inner), out);

    /* the key is gone from the stack before the call returns */
    memset(k, 0, sizeof(k));
    memset(pad, 0, sizeof(pad));
    memset(inner, 0, sizeof(inner));
    return ok;
}

static int b_hmac_sha256(bvm *vm)
{
    uint8_t mac[SHA256_LEN];
    size_t klen = 0;
    size_t mlen = 0;
    const uint8_t *key = data_arg(vm, 1, &klen, "hmac_sha256(key, data)");
    const uint8_t *m = data_arg(vm, 2, &mlen, "hmac_sha256(key, data)");

    if (!hmac_sha256(key, klen, m, mlen, mac))
    {
        be_raise(vm, "internal_error", "hmac_sha256 failed");
    }

    be_pushbytes(vm, mac, sizeof(mac));
    be_return(vm);
}

static int b_ct_equal(bvm *vm)
{
    size_t alen = 0;
    size_t blen = 0;
    const uint8_t *a = data_arg(vm, 1, &alen, "ct_equal(a, b)");
    const uint8_t *b = data_arg(vm, 2, &blen, "ct_equal(a, b)");

    be_pushbool(vm, addon_ct_equal(a, alen, b, blen));
    be_return(vm);
}

/* ---- audit -------------------------------------------------------------- */

static int b_audit(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    char detail[SECURITY_LOG_DETAIL_LEN];

    if (be_top(vm) < 1 || !be_isstring(vm, 1) ||
        (be_top(vm) >= 2 && !be_isnil(vm, 2) && !be_isstring(vm, 2)))
    {
        be_raise(vm, "type_error", "audit(what [, detail]): texts");
    }

    /* one record per 10 s per add-on: its own ring of the security log
       holds 128, and a record costs a flash write */
    if (!addon_audit_take(&s->audit_last_ms, addon_now_ms()))
    {
        s->audits_dropped++;
        be_pushbool(vm, false);
        be_return(vm);
    }

    addon_audit_detail(detail, sizeof(detail), be_tostring(vm, 1),
                       (be_top(vm) >= 2 && be_isstring(vm, 2))
                       ? be_tostring(vm, 2) : "");
    /* who is the add-on's id, whatever it says: never blocks */
    security_log_event(SECURITY_LOG_ADDON_AUDIT, SECURITY_LOG_VIA_DEVICE,
                       s->man.id, detail);
    be_pushbool(vm, true);
    be_return(vm);
}

/* ---- load ---------------------------------------------------------------- */

static char s_path[64] EXT_RAM_BSS_ATTR;

/* a file of the add-on's own folder, read into PSRAM; the I/O wait is not
   charged to the callback */
static char *read_own(addon_slot_t *s, const char *name, size_t *len,
                      esp_err_t *err)
{
    size_t size = 0;
    int64_t t0 = esp_timer_get_time();
    char *buf = NULL;

    snprintf(s_path, sizeof(s_path), ADDON_ROOT "/%s/%s", s->dir, name);
    *err = filesystem_size(s_path, &size);

    if (*err == ESP_OK && s->src_total + size > ADDON_SRC_MAX)
    {
        *err = ESP_ERR_INVALID_SIZE;
    }
    else if (*err == ESP_OK)
    {
        buf = heap_caps_malloc(size + 1, MALLOC_CAP_SPIRAM);
        *err = (buf == NULL) ? ESP_ERR_NO_MEM
             : filesystem_read(s_path, buf, size + 1, len);

        if (*err != ESP_OK)
        {
            heap_caps_free(buf);
            buf = NULL;
        }
    }

    addon_vm_io(esp_timer_get_time() - t0);
    return buf;
}

static int b_load(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "load(\"file.be\")");
    }

    const char *name = be_tostring(vm, 1);

    /* its own folder only: a name of A-Z a-z 0-9 _ - . ending in .be, no
       '/', no "..", nothing absolute */
    if (!addon_file_name_ok(name))
    {
        be_raise(vm, "value_error", "load: a file of the add-on's folder, "
                 "1 to 31 of A-Z a-z 0-9 _ - . ending in .be");
    }

    /* 2026-12-29: the folder was replaced by an upgrade: not the new files.
       The check and the read under the folder lock (recursive; this runs on
       the addon_run task), so a swap cannot land between them; any raise
       comes after the unlock */
    bool replaced;
    esp_err_t err = ESP_OK;
    size_t len = 0;
    char *src = NULL;

    addon_folder_lock();
    addon_lock();
    replaced = s->replaced[0] != '\0';
    addon_unlock();

    if (!replaced)
    {
        src = read_own(s, name, &len, &err);
    }

    addon_folder_unlock();

    if (replaced)
    {
        be_raise(vm, "io_error", ADDON_WCA_LOAD_REPLACED);
    }

    if (src == NULL)
    {
        be_raise(vm, (err == ESP_ERR_INVALID_SIZE) ? "value_error" : "io_error",
                 (err == ESP_ERR_INVALID_SIZE) ? "load: the add-on's source would "
                 "pass 96 KB" : (err == ESP_ERR_NOT_FOUND) ? "load: no such file"
                 : "load: the file could not be read");
    }

    s->src_total += (uint32_t)len;

    /* compiled, then the text freed before anything can raise */
    int r = be_loadbuffer(vm, name, src, len);

    heap_caps_free(src);

    if (r != BE_OK)
    {
        s->oom = s->oom || (r == BE_MALLOC_FAIL);
        be_raise(vm, (be_top(vm) >= 2 && be_isstring(vm, -2))
                     ? be_tostring(vm, -2) : "syntax_error",
                 (be_top(vm) >= 1 && be_isstring(vm, -1))
                     ? be_tostring(vm, -1) : "load: it did not compile");
    }

    be_call(vm, 0);                     /* its value replaces the closure */
    be_return(vm);
}

void addon_bind_lib_register(bvm *vm)
{
    be_regfunc(vm, "random_u32", b_random_u32);
    be_regfunc(vm, "random_bytes", b_random_bytes);
    be_regfunc(vm, "clock", b_clock);
    be_regfunc(vm, "memory", b_memory);
    be_regfunc(vm, "crc", b_crc);
    be_regfunc(vm, "sha256", b_sha256);
    be_regfunc(vm, "hmac_sha256", b_hmac_sha256);
    be_regfunc(vm, "ct_equal", b_ct_equal);
    be_regfunc(vm, "audit", b_audit);
    be_regfunc(vm, "load", b_load);
    addon_bind_wire_register(vm);
    addon_bind_crypto_register(vm);    /* addon_bind_crypto.c (2026-12-31) */
}
