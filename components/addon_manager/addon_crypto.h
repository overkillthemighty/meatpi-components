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
 * @file addon_crypto.h
 * @brief The add-ons' crypto module (2026-12-31): the Berry module `crypto`,
 *        always allowed, no permission. Pure computation over bytes the
 *        add-on hands in: it reads no device or user data, keeps nothing
 *        between calls and opens no key store. The pure parts (the hashes,
 *        HMAC, HKDF, AES, the argument rules and their sentences:
 *        addon_crypto_core.c; ECDH on secp160r1, secp256r1 and x25519:
 *        addon_crypto_ecdh.c) run over mbedTLS and are host-tested with
 *        known-answer vectors; the binding is addon_bind_crypto.c.
 *
 *        Every mbedTLS context is freed on every path and the C-side
 *        buffers that held a key, a secret or plain text are wiped before a
 *        call returns.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

struct bvm;

#define ADDON_CRYPTO_MAX        4096    /* bytes of input a call            */
#define ADDON_CRYPTO_RANDOM_MAX 256     /* crypto.random(n)                 */
#define ADDON_CRYPTO_HKDF_MAX   255     /* crypto.hkdf_sha256 len           */
#define ADDON_CRYPTO_BLOCK      16      /* the AES block                    */
#define ADDON_CRYPTO_PUB_MAX    64      /* the longest raw X||Y             */
#define ADDON_CRYPTO_PRIV_MAX   32      /* the longest private key          */
#define ADDON_CRYPTO_SECRET_MAX 32      /* the longest shared secret        */
#define ADDON_CRYPTO_WHY_LEN    80      /* a refusal sentence, with the NUL */

/** Why a call gave nothing (the nil cases) or could not be done. */
typedef enum
{
    ADDON_CRYPTO_OK = 0,
    ADDON_CRYPTO_BAD_PAD,       /* decrypt: the PKCS7 padding is wrong     */
    ADDON_CRYPTO_BAD_PEER_LEN,  /* the peer key has a length no form has   */
    ADDON_CRYPTO_BAD_PEER,      /* the peer key is not on the curve        */
    ADDON_CRYPTO_LOW_ORDER,     /* x25519: the peer key gives no secret    */
    ADDON_CRYPTO_BAD_PRIV,      /* the add-on's own private key is invalid */
    ADDON_CRYPTO_BAD_ARG,       /* a size the rules above forbid           */
    ADDON_CRYPTO_FAIL,          /* mbedTLS failed (memory)                 */
} addon_crypto_rc_t;

/** The sentence `crypto.error()` gives for a nil result: "bad padding",
 *  "peer key has the wrong length", "peer key is not on the curve",
 *  "peer key is a low-order point"; "" for OK and for the rest. */
const char *addon_crypto_rc_text(addon_crypto_rc_t rc);

/* ---- the argument rules (addon_crypto_core.c): each returns true when the
 *      argument is fine, else false with the 400-style sentence in
 *      @p why (ADDON_CRYPTO_WHY_LEN). @p fn is "aes_cbc_encrypt" and so on:
 *      the sentence is "crypto.<fn>: <field> is ...". ---------------------- */

/** @p len is at most ADDON_CRYPTO_MAX: "4096 bytes a call at most". */
bool addon_crypto_check_input(const char *fn, size_t len, char *why);

/** An AES key: 16 or 32 bytes. */
bool addon_crypto_check_key(const char *fn, size_t len, char *why);

/** @p field must be exactly @p want bytes: "crypto.<fn>: <field> is 16 bytes". */
bool addon_crypto_check_exact(const char *fn, const char *field, size_t len,
                              size_t want, char *why);

/** CBC without padding takes whole blocks: "data is a multiple of 16 bytes
 *  without pad". With @p pad any length is fine on encrypt; decrypt checks
 *  its own (a bad length is a nil, not an error). */
bool addon_crypto_check_cbc(const char *fn, size_t len, bool pad, char *why);

/** An int in @p lo to @p hi: "crypto.<fn>: <field> is <lo> to <hi>". */
bool addon_crypto_check_range(const char *fn, const char *field, int64_t v,
                              int64_t lo, int64_t hi, char *why);

/* ---- hashes, MAC, KDF (addon_crypto_core.c); false: mbedTLS failed ------ */

bool addon_crypto_md5(const uint8_t *data, size_t len, uint8_t out[16]);
bool addon_crypto_sha256(const uint8_t *data, size_t len, uint8_t out[32]);

/** RFC 2104; a key longer than the 64-byte block is hashed first. */
bool addon_crypto_hmac_sha256(const uint8_t *key, size_t klen,
                              const uint8_t *data, size_t len, uint8_t out[32]);

/**
 * RFC 5869 with HMAC-SHA-256: an empty (or NULL) @p salt is 32 zero bytes,
 * @p info may be empty. @p olen is 1 to 255, else ADDON_CRYPTO_BAD_ARG.
 */
addon_crypto_rc_t addon_crypto_hkdf_sha256(const uint8_t *ikm, size_t ilen,
                                           const uint8_t *salt, size_t slen,
                                           const uint8_t *info, size_t nlen,
                                           uint8_t *out, size_t olen);

/* ---- AES (addon_crypto_core.c) ------------------------------------------ */

/**
 * AES-CBC, key 16 or 32 bytes, @p iv 16 bytes (not changed). Encrypt with
 * @p pad adds PKCS7 (the output is (len / 16 + 1) * 16 bytes); without it
 * @p len must be a multiple of 16 (else ADDON_CRYPTO_BAD_ARG). Decrypt with
 * @p pad removes it: a length that is not a positive multiple of 16, or
 * padding that is wrong, is ADDON_CRYPTO_BAD_PAD and @p out is wiped.
 * @p cap is the room of @p out, at least len + 16 (encrypt) or len.
 */
addon_crypto_rc_t addon_crypto_aes_cbc(bool encrypt, const uint8_t *key, size_t klen,
                                       const uint8_t iv[16], const uint8_t *in,
                                       size_t len, bool pad, uint8_t *out,
                                       size_t cap, size_t *outlen);

/** One block through AES-ECB. */
addon_crypto_rc_t addon_crypto_aes_ecb(bool encrypt, const uint8_t *key, size_t klen,
                                       const uint8_t in[16], uint8_t out[16]);

/** AES-CTR: the 16-byte counter block @p nonce counts up as one big-endian
 *  number (NIST SP 800-38A F.5); same call for either direction. */
addon_crypto_rc_t addon_crypto_aes_ctr(const uint8_t *key, size_t klen,
                                       const uint8_t nonce[16], const uint8_t *in,
                                       size_t len, uint8_t *out);

/* ---- ECDH (addon_crypto_ecdh.c) ----------------------------------------- */

typedef enum
{
    ADDON_CURVE_SECP160R1 = 0,
    ADDON_CURVE_SECP256R1,
    ADDON_CURVE_X25519,
    ADDON_CURVE_UNKNOWN,
} addon_curve_t;

/** "secp160r1", "secp256r1" or "x25519" (exactly); else ADDON_CURVE_UNKNOWN. */
addon_curve_t addon_crypto_curve(const char *name);
const char *addon_crypto_curve_name(addon_curve_t c);

/** A private key: 21 bytes (secp160r1: its order has 161 bits), 32, 32; the
 *  short ones big endian, x25519 as RFC 7748 writes it (clamped on use). */
size_t addon_crypto_priv_len(addon_curve_t c);

/** A public key as raw X||Y, big endian: 40, 64; x25519: the 32-byte u. */
size_t addon_crypto_pub_len(addon_curve_t c);

/** The shared secret, the X coordinate: 20, 32; x25519: the 32-byte u. */
size_t addon_crypto_secret_len(addon_curve_t c);

/** @p c is a curve name in the rule: false with "crypto.<fn>: curve is ...". */
bool addon_crypto_check_curve(const char *fn, const char *name, addon_curve_t *c,
                              char *why);

/** @p priv has the curve's length: "crypto.<fn>: priv is 21 bytes for secp160r1". */
bool addon_crypto_check_priv(const char *fn, addon_curve_t c, size_t len, char *why);

/** A fresh private key (esp_fill_random) and its public key. */
addon_crypto_rc_t addon_crypto_ecdh_keypair(addon_curve_t c, uint8_t *priv,
                                            uint8_t *pub);

/** The public key of @p priv (ADDON_CRYPTO_BAD_PRIV: 0 or not below the order). */
addon_crypto_rc_t addon_crypto_ecdh_pub(addon_curve_t c, const uint8_t *priv,
                                        uint8_t *pub);

/**
 * The shared secret of @p priv and the peer's public key (raw X||Y, or
 * 0x04||X||Y; x25519 the 32-byte u). A key of another length, a point not on
 * the curve and (x25519) a point of small order are refused with a nil's
 * reason (BAD_PEER_LEN, BAD_PEER, LOW_ORDER); @p secret is left untouched.
 */
addon_crypto_rc_t addon_crypto_ecdh_shared(addon_curve_t c, const uint8_t *priv,
                                           const uint8_t *peer, size_t plen,
                                           uint8_t *secret);

/** The module `crypto` (always allowed), registered as the global `crypto`. */
void addon_bind_crypto_register(struct bvm *vm);
