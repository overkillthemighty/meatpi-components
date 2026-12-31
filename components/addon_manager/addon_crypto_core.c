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
 * @file addon_crypto_core.c
 * @brief PURE (over mbedTLS, no ESP calls): the hashes, HMAC, HKDF and AES of
 *        the add-ons' `crypto` module (2026-12-31), and the rules for its
 *        arguments with their sentences. Host-tested with known-answer
 *        vectors (RFC 1321, FIPS 180, RFC 4231, RFC 5869, NIST SP 800-38A).
 *
 *        Every context is freed and every buffer that held a key or a
 *        secret is wiped (mbedtls_platform_zeroize) before a function
 *        returns, on every path.
 */
/* the legacy aes and ecp headers declare their functions only for private use */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS

#include "addon_crypto.h"

#include <stdio.h>
#include <string.h>

#include "mbedtls/platform_util.h"
#include "mbedtls/private/aes.h"
#include "psa/crypto.h"

#define SHA_LEN   32
#define SHA_BLOCK 64
#define PARTS_MAX 4

static void wipe(void *p, size_t n)
{
    mbedtls_platform_zeroize(p, n);
}

/* ---- the argument rules --------------------------------------------------- */

bool addon_crypto_check_input(const char *fn, size_t len, char *why)
{
    if (len <= ADDON_CRYPTO_MAX)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN, "crypto.%s: 4096 bytes a call at most", fn);
    return false;
}

bool addon_crypto_check_key(const char *fn, size_t len, char *why)
{
    if (len == 16 || len == 32)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN, "crypto.%s: key is 16 or 32 bytes", fn);
    return false;
}

bool addon_crypto_check_exact(const char *fn, const char *field, size_t len,
                              size_t want, char *why)
{
    if (len == want)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN, "crypto.%s: %s is %u bytes", fn, field,
             (unsigned)want);
    return false;
}

bool addon_crypto_check_cbc(const char *fn, size_t len, bool pad, char *why)
{
    if (pad || (len % ADDON_CRYPTO_BLOCK) == 0)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN,
             "crypto.%s: data is a multiple of 16 bytes without pad", fn);
    return false;
}

bool addon_crypto_check_range(const char *fn, const char *field, int64_t v,
                              int64_t lo, int64_t hi, char *why)
{
    if (v >= lo && v <= hi)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN, "crypto.%s: %s is %d to %d", fn, field,
             (int)lo, (int)hi);
    return false;
}

const char *addon_crypto_rc_text(addon_crypto_rc_t rc)
{
    switch (rc)
    {
        case ADDON_CRYPTO_BAD_PAD:      return "bad padding";
        case ADDON_CRYPTO_BAD_PEER_LEN: return "peer key has the wrong length";
        case ADDON_CRYPTO_BAD_PEER:     return "peer key is not on the curve";
        case ADDON_CRYPTO_LOW_ORDER:    return "peer key is a low-order point";
        default:                        return "";
    }
}

/* ---- hashes --------------------------------------------------------------- */

/* a hash of @p n parts (at most PARTS_MAX) laid end to end, through PSA as the
   firmware's other hashes are (the legacy mbedtls_md5 does not exist where
   the ROM MD5 is used, as on the ESP32-S3); the digest is @p want bytes */
static bool hash_v(psa_algorithm_t alg, const uint8_t *const *p, const size_t *l, int n,
                   uint8_t *out, size_t want)
{
    psa_hash_operation_t op = psa_hash_operation_init();
    size_t got = 0;
    bool ok = psa_crypto_init() == PSA_SUCCESS &&
              psa_hash_setup(&op, alg) == PSA_SUCCESS;

    for (int i = 0; ok && i < n; i++)
    {
        ok = (l[i] == 0) || psa_hash_update(&op, p[i], l[i]) == PSA_SUCCESS;
    }

    ok = ok && psa_hash_finish(&op, out, want, &got) == PSA_SUCCESS && got == want;

    if (!ok)
    {
        (void)psa_hash_abort(&op);
    }

    return ok;
}

bool addon_crypto_md5(const uint8_t *data, size_t len, uint8_t out[16])
{
    return hash_v(PSA_ALG_MD5, &data, &len, 1, out, 16);
}

static bool sha256_v(const uint8_t *const *p, const size_t *l, int n, uint8_t out[SHA_LEN])
{
    return hash_v(PSA_ALG_SHA_256, p, l, n, out, SHA_LEN);
}

bool addon_crypto_sha256(const uint8_t *data, size_t len, uint8_t out[32])
{
    return sha256_v(&data, &len, 1, out);
}

/* RFC 2104 over up to three parts laid end to end: HKDF's T(i-1) || info || i */
static bool hmac_v(const uint8_t *key, size_t klen, const uint8_t *const *p,
                   const size_t *l, int n, uint8_t out[SHA_LEN])
{
    uint8_t k[SHA_BLOCK] = { 0 };
    uint8_t pad[SHA_BLOCK];
    uint8_t inner[SHA_LEN];
    const uint8_t *parts[PARTS_MAX];
    size_t lens[PARTS_MAX];
    bool ok = true;

    if (klen > SHA_BLOCK)
    {
        ok = addon_crypto_sha256(key, klen, k);
    }
    else if (klen > 0)
    {
        memcpy(k, key, klen);
    }

    for (size_t i = 0; i < SHA_BLOCK; i++)
    {
        pad[i] = k[i] ^ 0x36;
    }

    parts[0] = pad;
    lens[0] = sizeof(pad);

    for (int i = 0; i < n && i < PARTS_MAX - 1; i++)
    {
        parts[i + 1] = p[i];
        lens[i + 1] = l[i];
    }

    ok = ok && sha256_v(parts, lens, n + 1, inner);

    for (size_t i = 0; i < SHA_BLOCK; i++)
    {
        pad[i] = k[i] ^ 0x5c;
    }

    parts[1] = inner;
    lens[1] = sizeof(inner);
    ok = ok && sha256_v(parts, lens, 2, out);

    wipe(k, sizeof(k));
    wipe(pad, sizeof(pad));
    wipe(inner, sizeof(inner));
    return ok;
}

bool addon_crypto_hmac_sha256(const uint8_t *key, size_t klen, const uint8_t *data,
                              size_t len, uint8_t out[32])
{
    return hmac_v(key, klen, &data, &len, 1, out);
}

/* ---- HKDF (RFC 5869) ------------------------------------------------------ */

addon_crypto_rc_t addon_crypto_hkdf_sha256(const uint8_t *ikm, size_t ilen,
                                           const uint8_t *salt, size_t slen,
                                           const uint8_t *info, size_t nlen,
                                           uint8_t *out, size_t olen)
{
    static const uint8_t ZERO_SALT[SHA_LEN] = { 0 };
    uint8_t prk[SHA_LEN];
    uint8_t t[SHA_LEN];
    size_t tlen = 0;
    size_t done = 0;
    uint8_t counter = 1;
    addon_crypto_rc_t rc = ADDON_CRYPTO_OK;

    if (olen < 1 || olen > ADDON_CRYPTO_HKDF_MAX)
    {
        return ADDON_CRYPTO_BAD_ARG;
    }

    if (salt == NULL || slen == 0)
    {
        salt = ZERO_SALT;
        slen = sizeof(ZERO_SALT);
    }

    if (!hmac_v(salt, slen, &ikm, &ilen, 1, prk))
    {
        wipe(prk, sizeof(prk));
        return ADDON_CRYPTO_FAIL;
    }

    while (done < olen && rc == ADDON_CRYPTO_OK)
    {
        const uint8_t *p[3] = { t, info, &counter };
        size_t l[3] = { tlen, nlen, 1 };
        size_t take = olen - done;

        if (!hmac_v(prk, sizeof(prk), p, l, 3, t))
        {
            rc = ADDON_CRYPTO_FAIL;
            break;
        }

        tlen = SHA_LEN;
        take = (take < SHA_LEN) ? take : SHA_LEN;
        memcpy(out + done, t, take);
        done += take;
        counter++;
    }

    if (rc != ADDON_CRYPTO_OK)
    {
        wipe(out, olen);
    }

    wipe(prk, sizeof(prk));
    wipe(t, sizeof(t));
    return rc;
}

/* ---- AES ------------------------------------------------------------------ */

/* a context set for one direction; false for a key size mbedTLS refuses */
static bool aes_start(mbedtls_aes_context *c, bool encrypt, const uint8_t *key, size_t klen)
{
    mbedtls_aes_init(c);

    if (klen != 16 && klen != 32)
    {
        return false;
    }

    return (encrypt ? mbedtls_aes_setkey_enc(c, key, (unsigned)klen * 8)
                    : mbedtls_aes_setkey_dec(c, key, (unsigned)klen * 8)) == 0;
}

/* encrypt: whole blocks of @p in, then the last one built here with its pad */
static addon_crypto_rc_t cbc_encrypt(mbedtls_aes_context *c, uint8_t iv[16],
                                     const uint8_t *in, size_t len, bool pad,
                                     uint8_t *out, size_t cap, size_t *outlen)
{
    size_t whole = len - (len % ADDON_CRYPTO_BLOCK);
    size_t rest = len - whole;
    size_t total = pad ? whole + ADDON_CRYPTO_BLOCK : whole;
    uint8_t last[ADDON_CRYPTO_BLOCK];
    addon_crypto_rc_t rc = ADDON_CRYPTO_OK;

    if (cap < total || (!pad && rest != 0))
    {
        return ADDON_CRYPTO_BAD_ARG;
    }

    if (whole > 0 &&
        mbedtls_aes_crypt_cbc(c, MBEDTLS_AES_ENCRYPT, whole, iv, in, out) != 0)
    {
        return ADDON_CRYPTO_FAIL;
    }

    if (pad)
    {
        memcpy(last, in + whole, rest);
        memset(last + rest, (int)(ADDON_CRYPTO_BLOCK - rest), ADDON_CRYPTO_BLOCK - rest);

        if (mbedtls_aes_crypt_cbc(c, MBEDTLS_AES_ENCRYPT, sizeof(last), iv, last,
                                  out + whole) != 0)
        {
            rc = ADDON_CRYPTO_FAIL;
        }

        wipe(last, sizeof(last));
    }

    *outlen = total;
    return rc;
}

/* decrypt, and with @p pad check and cut the PKCS7 padding (every byte of it
   looked at, whatever the first wrong one is) */
static addon_crypto_rc_t cbc_decrypt(mbedtls_aes_context *c, uint8_t iv[16],
                                     const uint8_t *in, size_t len, bool pad,
                                     uint8_t *out, size_t cap, size_t *outlen)
{
    if (cap < len || (len % ADDON_CRYPTO_BLOCK) != 0 || (pad && len == 0))
    {
        return pad ? ADDON_CRYPTO_BAD_PAD : ADDON_CRYPTO_BAD_ARG;
    }

    if (len > 0 && mbedtls_aes_crypt_cbc(c, MBEDTLS_AES_DECRYPT, len, iv, in, out) != 0)
    {
        return ADDON_CRYPTO_FAIL;
    }

    *outlen = len;

    if (!pad)
    {
        return ADDON_CRYPTO_OK;
    }

    unsigned p = out[len - 1];
    unsigned bad = (p == 0) | (p > ADDON_CRYPTO_BLOCK);

    for (size_t i = 0; i < ADDON_CRYPTO_BLOCK; i++)
    {
        unsigned in_pad = (i < p);
        unsigned byte = out[len - 1 - i];

        bad |= in_pad & (byte != p);
    }

    if (bad)
    {
        wipe(out, len);
        *outlen = 0;
        return ADDON_CRYPTO_BAD_PAD;
    }

    wipe(out + len - p, p);
    *outlen = len - p;
    return ADDON_CRYPTO_OK;
}

addon_crypto_rc_t addon_crypto_aes_cbc(bool encrypt, const uint8_t *key, size_t klen,
                                       const uint8_t iv16[16], const uint8_t *in,
                                       size_t len, bool pad, uint8_t *out,
                                       size_t cap, size_t *outlen)
{
    mbedtls_aes_context c;
    uint8_t iv[ADDON_CRYPTO_BLOCK];
    addon_crypto_rc_t rc;

    *outlen = 0;
    memcpy(iv, iv16, sizeof(iv));

    if (!aes_start(&c, encrypt, key, klen))
    {
        mbedtls_aes_free(&c);
        wipe(iv, sizeof(iv));
        return ADDON_CRYPTO_BAD_ARG;
    }

    rc = encrypt ? cbc_encrypt(&c, iv, in, len, pad, out, cap, outlen)
                 : cbc_decrypt(&c, iv, in, len, pad, out, cap, outlen);
    mbedtls_aes_free(&c);
    wipe(iv, sizeof(iv));
    return rc;
}

addon_crypto_rc_t addon_crypto_aes_ecb(bool encrypt, const uint8_t *key, size_t klen,
                                       const uint8_t in[16], uint8_t out[16])
{
    mbedtls_aes_context c;
    addon_crypto_rc_t rc = ADDON_CRYPTO_OK;

    if (!aes_start(&c, encrypt, key, klen))
    {
        rc = ADDON_CRYPTO_BAD_ARG;
    }
    else if (mbedtls_aes_crypt_ecb(&c, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT,
                                   in, out) != 0)
    {
        rc = ADDON_CRYPTO_FAIL;
    }

    mbedtls_aes_free(&c);
    return rc;
}

addon_crypto_rc_t addon_crypto_aes_ctr(const uint8_t *key, size_t klen,
                                       const uint8_t nonce[16], const uint8_t *in,
                                       size_t len, uint8_t *out)
{
    mbedtls_aes_context c;
    uint8_t counter[ADDON_CRYPTO_BLOCK];
    uint8_t stream[ADDON_CRYPTO_BLOCK] = { 0 };
    size_t off = 0;
    addon_crypto_rc_t rc = ADDON_CRYPTO_OK;

    memcpy(counter, nonce, sizeof(counter));

    if (!aes_start(&c, true, key, klen))
    {
        rc = ADDON_CRYPTO_BAD_ARG;
    }
    else if (len > 0 && mbedtls_aes_crypt_ctr(&c, len, &off, counter, stream, in, out) != 0)
    {
        rc = ADDON_CRYPTO_FAIL;
    }

    mbedtls_aes_free(&c);
    wipe(counter, sizeof(counter));
    wipe(stream, sizeof(stream));
    return rc;
}
