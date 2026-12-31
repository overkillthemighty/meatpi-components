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
 * @file addon_bind_crypto.c
 * @brief The Berry module `crypto` (2026-12-31; always allowed, no permission:
 *        pure computation over what the add-on hands in, no device or user
 *        data; the rules and the maths are addon_crypto_core.c and
 *        addon_crypto_ecdh.c). Arguments are bytes or texts, results bytes.
 *
 *   crypto.md5(data) -> bytes(16)            crypto.sha256(data) -> bytes(32)
 *   crypto.hmac_sha256(key, data) -> bytes(32)
 *   crypto.hkdf_sha256(ikm, salt, info, len) -> bytes(len)     len 1 to 255
 *   crypto.aes_cbc_encrypt(key, iv, data [, pad]) -> bytes
 *   crypto.aes_cbc_decrypt(key, iv, data [, pad]) -> bytes | nil
 *       key 16 or 32 bytes, iv 16, pad true by default (PKCS7); without pad
 *       the data is a multiple of 16 (else value_error). A decrypt with pad
 *       that finds bad padding, or data that is no whole blocks, is nil
 *       (not an error: a device's garbage must not stop the add-on).
 *   crypto.aes_ecb_encrypt(key, block) / aes_ecb_decrypt(key, block) -> bytes(16)
 *   crypto.aes_ctr(key, nonce, data) -> bytes   the 16-byte counter counts up
 *   crypto.random(n) -> bytes                   n 1 to 256 (esp_fill_random)
 *   crypto.ecdh_keypair(curve) -> {priv, pub}
 *   crypto.ecdh_shared(curve, priv, peer_pub) -> bytes | nil
 *       curve "secp160r1", "secp256r1" or "x25519"; pub is raw X||Y, peer_pub
 *       also 0x04||X||Y; the secret is the X coordinate (20, 32, 32 bytes).
 *       A peer key of the wrong length, off the curve or (x25519) of small
 *       order is nil, and crypto.error() says why.
 *   crypto.error() -> text | nil   why the last nil-capable call gave nil
 *
 * Inputs are 4096 bytes a call at most (value_error). A refusal of the
 * add-on's own arguments is a value_error with a sentence naming the field
 * and the range; one caused by a device's data (padding, the peer key) is
 * nil. Output of the AES calls is built in a Berry buffer (charged to the
 * add-on, wiped before it is dropped), never in a static or on the
 * 16 KB task stack; the C buffers of keys are wiped before a call returns.
 * The last nil's reason lives in the add-on's own `crypto` module (the
 * member `_why`), so add-ons do not see each other's.
 */
#include "addon_crypto.h"
#include "addon_vm_credit.h"

#include <stdio.h>
#include <string.h>

#include "esp_random.h"
#include "esp_timer.h"
#include "mbedtls/platform_util.h"

#include "berry.h"

#define WHY_KEY "_why"

static const uint8_t EMPTY[1] = { 0 };   /* an empty bytes has no buffer */

static const char *const USAGE_CBC = "crypto.aes_cbc_encrypt(key, iv, data [, pad])";

/* argument @p i as bytes (a bytes object or a text), at most 4 KB */
static const uint8_t *data_arg(bvm *vm, int i, size_t *len, const char *fn,
                               const char *usage)
{
    const uint8_t *p = NULL;
    char why[ADDON_CRYPTO_WHY_LEN];

    if (be_top(vm) >= i && be_isbytes(vm, i))
    {
        p = be_tobytes(vm, i, len);
        p = (p == NULL && *len == 0) ? EMPTY : p;
    }
    else if (be_top(vm) >= i && be_isstring(vm, i))
    {
        p = (const uint8_t *)be_tostring(vm, i);
        *len = (size_t)be_strlen(vm, i);
    }

    if (p == NULL)
    {
        be_raise(vm, "type_error", usage);
    }

    if (!addon_crypto_check_input(fn, *len, why))
    {
        be_raise(vm, "value_error", why);
    }

    return p;
}

static void value_error(bvm *vm, const char *why)
{
    be_raise(vm, "value_error", why);
}

/* the reason of the last nil is kept in this VM's module; "" is none */
static void set_why(bvm *vm, const char *why)
{
    be_getglobal(vm, "crypto");
    be_pushstring(vm, why);
    be_setmember(vm, -2, WHY_KEY);
    be_pop(vm, 2);
}

/* nil, with its reason for crypto.error() */
static int refuse(bvm *vm, addon_crypto_rc_t rc)
{
    set_why(vm, addon_crypto_rc_text(rc));
    be_return_nil(vm);
}

static int c_error(bvm *vm)
{
    const char *why = "";

    be_getglobal(vm, "crypto");
    be_getmember(vm, -1, WHY_KEY);

    if (be_isstring(vm, -1))
    {
        why = be_tostring(vm, -1);
    }

    if (why[0] == '\0')
    {
        be_return_nil(vm);
    }

    be_pushstring(vm, why);
    be_return(vm);
}

/* ---- hashes ----------------------------------------------------------------- */

static int c_md5(bvm *vm)
{
    uint8_t out[16];
    size_t len = 0;
    const uint8_t *d = data_arg(vm, 1, &len, "md5", "crypto.md5(data)");

    if (!addon_crypto_md5(d, len, out))
    {
        be_raise(vm, "internal_error", "crypto.md5 failed");
    }

    be_pushbytes(vm, out, sizeof(out));
    be_return(vm);
}

static int c_sha256(bvm *vm)
{
    uint8_t out[32];
    size_t len = 0;
    const uint8_t *d = data_arg(vm, 1, &len, "sha256", "crypto.sha256(data)");

    if (!addon_crypto_sha256(d, len, out))
    {
        be_raise(vm, "internal_error", "crypto.sha256 failed");
    }

    be_pushbytes(vm, out, sizeof(out));
    be_return(vm);
}

static int c_hmac_sha256(bvm *vm)
{
    uint8_t out[32];
    size_t klen = 0;
    size_t len = 0;
    const char *u = "crypto.hmac_sha256(key, data)";
    const uint8_t *k = data_arg(vm, 1, &klen, "hmac_sha256", u);
    const uint8_t *d = data_arg(vm, 2, &len, "hmac_sha256", u);
    bool ok = addon_crypto_hmac_sha256(k, klen, d, len, out);

    if (!ok)
    {
        be_raise(vm, "internal_error", "crypto.hmac_sha256 failed");
    }

    be_pushbytes(vm, out, sizeof(out));
    mbedtls_platform_zeroize(out, sizeof(out));
    be_return(vm);
}

static int c_hkdf_sha256(bvm *vm)
{
    uint8_t out[ADDON_CRYPTO_HKDF_MAX];
    size_t ilen = 0;
    size_t slen = 0;
    size_t nlen = 0;
    char why[ADDON_CRYPTO_WHY_LEN];
    const char *u = "crypto.hkdf_sha256(ikm, salt, info, len)";
    const uint8_t *ikm = data_arg(vm, 1, &ilen, "hkdf_sha256", u);
    const uint8_t *salt = (be_top(vm) >= 2 && be_isnil(vm, 2))
                          ? NULL : data_arg(vm, 2, &slen, "hkdf_sha256", u);
    const uint8_t *info = (be_top(vm) >= 3 && be_isnil(vm, 3))
                          ? NULL : data_arg(vm, 3, &nlen, "hkdf_sha256", u);

    if (be_top(vm) < 4 || !be_isint(vm, 4))
    {
        be_raise(vm, "type_error", u);
    }

    bint n = be_toint(vm, 4);

    if (!addon_crypto_check_range("hkdf_sha256", "len", (int64_t)n, 1,
                                  ADDON_CRYPTO_HKDF_MAX, why))
    {
        value_error(vm, why);
    }

    if (addon_crypto_hkdf_sha256(ikm, ilen, salt, slen, info, nlen, out, (size_t)n)
        != ADDON_CRYPTO_OK)
    {
        be_raise(vm, "internal_error", "crypto.hkdf_sha256 failed");
    }

    be_pushbytes(vm, out, (size_t)n);
    mbedtls_platform_zeroize(out, sizeof(out));
    be_return(vm);
}

/* ---- AES -------------------------------------------------------------------- */

/* the optional `pad` argument at @p i: true when absent or nil */
static bool pad_arg(bvm *vm, int i, const char *usage)
{
    if (be_top(vm) < i || be_isnil(vm, i))
    {
        return true;
    }

    if (!be_isbool(vm, i))
    {
        be_raise(vm, "type_error", usage);
    }

    return be_tobool(vm, i);
}

/* a call's room in a Berry buffer, left on the stack under the result */
static uint8_t *scratch(bvm *vm, size_t n)
{
    return (uint8_t *)be_pushbuffer(vm, (n > 0) ? n : 1);
}

/* the result bytes over the scratch buffer; the buffer's content is wiped */
static int give(bvm *vm, uint8_t *buf, size_t cap, size_t len)
{
    be_pushbytes(vm, buf, len);
    mbedtls_platform_zeroize(buf, cap);
    be_return(vm);
}

static int aes_cbc(bvm *vm, bool encrypt)
{
    const char *fn = encrypt ? "aes_cbc_encrypt" : "aes_cbc_decrypt";
    const char *u = encrypt ? USAGE_CBC : "crypto.aes_cbc_decrypt(key, iv, data [, pad])";
    char why[ADDON_CRYPTO_WHY_LEN];
    size_t klen = 0;
    size_t ilen = 0;
    size_t len = 0;
    const uint8_t *key = data_arg(vm, 1, &klen, fn, u);
    const uint8_t *iv = data_arg(vm, 2, &ilen, fn, u);
    const uint8_t *in = data_arg(vm, 3, &len, fn, u);
    bool pad = pad_arg(vm, 4, u);
    size_t cap = len + ADDON_CRYPTO_BLOCK;
    size_t n = 0;

    if (!addon_crypto_check_key(fn, klen, why) ||
        !addon_crypto_check_exact(fn, "iv", ilen, ADDON_CRYPTO_BLOCK, why) ||
        (encrypt && !addon_crypto_check_cbc(fn, len, pad, why)) ||
        (!encrypt && !pad && !addon_crypto_check_cbc(fn, len, pad, why)))
    {
        value_error(vm, why);
    }

    uint8_t *out = scratch(vm, cap);
    addon_crypto_rc_t rc = addon_crypto_aes_cbc(encrypt, key, klen, iv, in, len, pad, out,
                                                cap, &n);

    if (rc == ADDON_CRYPTO_OK)
    {
        set_why(vm, "");
        return give(vm, out, cap, n);
    }

    mbedtls_platform_zeroize(out, cap);

    if (rc == ADDON_CRYPTO_BAD_PAD)
    {
        return refuse(vm, rc);
    }

    be_raise(vm, "internal_error", "crypto.aes_cbc failed");
    return 0;
}

static int c_aes_cbc_encrypt(bvm *vm)
{
    return aes_cbc(vm, true);
}

static int c_aes_cbc_decrypt(bvm *vm)
{
    return aes_cbc(vm, false);
}

static int aes_ecb(bvm *vm, bool encrypt)
{
    const char *fn = encrypt ? "aes_ecb_encrypt" : "aes_ecb_decrypt";
    const char *u = encrypt ? "crypto.aes_ecb_encrypt(key, block)"
                            : "crypto.aes_ecb_decrypt(key, block)";
    char why[ADDON_CRYPTO_WHY_LEN];
    uint8_t out[ADDON_CRYPTO_BLOCK];
    size_t klen = 0;
    size_t blen = 0;
    const uint8_t *key = data_arg(vm, 1, &klen, fn, u);
    const uint8_t *in = data_arg(vm, 2, &blen, fn, u);

    if (!addon_crypto_check_key(fn, klen, why) ||
        !addon_crypto_check_exact(fn, "block", blen, ADDON_CRYPTO_BLOCK, why))
    {
        value_error(vm, why);
    }

    if (addon_crypto_aes_ecb(encrypt, key, klen, in, out) != ADDON_CRYPTO_OK)
    {
        be_raise(vm, "internal_error", "crypto.aes_ecb failed");
    }

    be_pushbytes(vm, out, sizeof(out));
    mbedtls_platform_zeroize(out, sizeof(out));
    be_return(vm);
}

static int c_aes_ecb_encrypt(bvm *vm)
{
    return aes_ecb(vm, true);
}

static int c_aes_ecb_decrypt(bvm *vm)
{
    return aes_ecb(vm, false);
}

static int c_aes_ctr(bvm *vm)
{
    const char *u = "crypto.aes_ctr(key, nonce, data)";
    char why[ADDON_CRYPTO_WHY_LEN];
    size_t klen = 0;
    size_t nlen = 0;
    size_t len = 0;
    const uint8_t *key = data_arg(vm, 1, &klen, "aes_ctr", u);
    const uint8_t *nonce = data_arg(vm, 2, &nlen, "aes_ctr", u);
    const uint8_t *in = data_arg(vm, 3, &len, "aes_ctr", u);

    if (!addon_crypto_check_key("aes_ctr", klen, why) ||
        !addon_crypto_check_exact("aes_ctr", "nonce", nlen, ADDON_CRYPTO_BLOCK, why))
    {
        value_error(vm, why);
    }

    uint8_t *out = scratch(vm, len);

    if (addon_crypto_aes_ctr(key, klen, nonce, in, len, out) != ADDON_CRYPTO_OK)
    {
        mbedtls_platform_zeroize(out, (len > 0) ? len : 1);
        be_raise(vm, "internal_error", "crypto.aes_ctr failed");
    }

    return give(vm, out, (len > 0) ? len : 1, len);
}

/* ---- random and ECDH -------------------------------------------------------- */

static int c_random(bvm *vm)
{
    uint8_t buf[ADDON_CRYPTO_RANDOM_MAX];
    char why[ADDON_CRYPTO_WHY_LEN];

    if (be_top(vm) < 1 || !be_isint(vm, 1))
    {
        be_raise(vm, "type_error", "crypto.random(n)");
    }

    bint n = be_toint(vm, 1);

    if (!addon_crypto_check_range("random", "n", (int64_t)n, 1, ADDON_CRYPTO_RANDOM_MAX, why))
    {
        value_error(vm, why);
    }

    esp_fill_random(buf, (size_t)n);
    be_pushbytes(vm, buf, (size_t)n);
    mbedtls_platform_zeroize(buf, sizeof(buf));
    be_return(vm);
}

static addon_curve_t curve_arg(bvm *vm, const char *fn, const char *usage)
{
    char why[ADDON_CRYPTO_WHY_LEN];
    addon_curve_t c;

    if (be_top(vm) < 1 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", usage);
    }

    if (!addon_crypto_check_curve(fn, be_tostring(vm, 1), &c, why))
    {
        value_error(vm, why);
    }

    return c;
}

/* map insert: the key and the value are on the stack top, the map's data at -3 */
static void put_bytes(bvm *vm, const char *key, const uint8_t *b, size_t n)
{
    be_pushstring(vm, key);
    be_pushbytes(vm, b, n);
    be_data_insert(vm, -3);
    be_pop(vm, 2);
}

static int c_ecdh_keypair(bvm *vm)
{
    uint8_t priv[ADDON_CRYPTO_PRIV_MAX];
    uint8_t pub[ADDON_CRYPTO_PUB_MAX];
    addon_curve_t c = curve_arg(vm, "ecdh_keypair", "crypto.ecdh_keypair(curve)");

    int64_t t0 = esp_timer_get_time();
    addon_crypto_rc_t rc = addon_crypto_ecdh_keypair(c, priv, pub);

    addon_vm_compute(esp_timer_get_time() - t0);    /* not the call's limit */

    if (rc != ADDON_CRYPTO_OK)
    {
        mbedtls_platform_zeroize(priv, sizeof(priv));
        be_raise(vm, "internal_error", "crypto.ecdh_keypair failed");
    }

    be_newobject(vm, "map");
    put_bytes(vm, "priv", priv, addon_crypto_priv_len(c));
    put_bytes(vm, "pub", pub, addon_crypto_pub_len(c));
    be_pop(vm, 1);                      /* the instance is left */
    mbedtls_platform_zeroize(priv, sizeof(priv));
    be_return(vm);
}

static int c_ecdh_shared(bvm *vm)
{
    const char *u = "crypto.ecdh_shared(curve, priv, peer_pub)";
    char why[ADDON_CRYPTO_WHY_LEN];
    uint8_t secret[ADDON_CRYPTO_SECRET_MAX];
    size_t plen = 0;
    size_t klen = 0;
    addon_curve_t c = curve_arg(vm, "ecdh_shared", u);
    const uint8_t *priv = data_arg(vm, 2, &plen, "ecdh_shared", u);
    const uint8_t *peer = data_arg(vm, 3, &klen, "ecdh_shared", u);

    if (!addon_crypto_check_priv("ecdh_shared", c, plen, why))
    {
        value_error(vm, why);
    }

    int64_t t0 = esp_timer_get_time();
    addon_crypto_rc_t rc = addon_crypto_ecdh_shared(c, priv, peer, klen, secret);

    addon_vm_compute(esp_timer_get_time() - t0);    /* not the call's limit */

    if (rc == ADDON_CRYPTO_OK)
    {
        set_why(vm, "");
        be_pushbytes(vm, secret, addon_crypto_secret_len(c));
        mbedtls_platform_zeroize(secret, sizeof(secret));
        be_return(vm);
    }

    if (rc == ADDON_CRYPTO_BAD_PRIV)
    {
        snprintf(why, sizeof(why), "crypto.ecdh_shared: priv is not a valid key for %s",
                 addon_crypto_curve_name(c));
        value_error(vm, why);
    }

    if (rc == ADDON_CRYPTO_BAD_PEER_LEN || rc == ADDON_CRYPTO_BAD_PEER ||
        rc == ADDON_CRYPTO_LOW_ORDER)
    {
        return refuse(vm, rc);
    }

    be_raise(vm, "internal_error", "crypto.ecdh_shared failed");
    return 0;
}

/* ---- the module ------------------------------------------------------------- */

static void member(bvm *vm, const char *name, bntvfunc f)
{
    be_pushntvfunction(vm, f);
    be_setmember(vm, -2, name);
    be_pop(vm, 1);
}

void addon_bind_crypto_register(bvm *vm)
{
    be_newmodule(vm);
    be_setname(vm, -1, "crypto");
    member(vm, "md5", c_md5);
    member(vm, "sha256", c_sha256);
    member(vm, "hmac_sha256", c_hmac_sha256);
    member(vm, "hkdf_sha256", c_hkdf_sha256);
    member(vm, "aes_cbc_encrypt", c_aes_cbc_encrypt);
    member(vm, "aes_cbc_decrypt", c_aes_cbc_decrypt);
    member(vm, "aes_ecb_encrypt", c_aes_ecb_encrypt);
    member(vm, "aes_ecb_decrypt", c_aes_ecb_decrypt);
    member(vm, "aes_ctr", c_aes_ctr);
    member(vm, "random", c_random);
    member(vm, "ecdh_keypair", c_ecdh_keypair);
    member(vm, "ecdh_shared", c_ecdh_shared);
    member(vm, "error", c_error);
    be_pushstring(vm, "");
    be_setmember(vm, -2, WHY_KEY);
    be_pop(vm, 1);
    be_setglobal(vm, "crypto");
    be_pop(vm, 1);
}
