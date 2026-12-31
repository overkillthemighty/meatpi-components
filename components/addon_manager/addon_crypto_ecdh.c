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
 * @file addon_crypto_ecdh.c
 * @brief ECDH for the add-ons' `crypto` module (2026-12-31), over mbedTLS's
 *        ECP: secp160r1, secp256r1 and x25519. Host-tested with vectors from
 *        python-ecdsa (the first two) and RFC 7748 section 6.1.
 *
 *        secp160r1 is not a curve mbedTLS ships. Its SEC 2 v1.0 parameters
 *        are loaded into an mbedtls_ecp_group by hand (the short Weierstrass
 *        code is generic: y^2 = x^3 + a x + b mod p, a = p - 3 = -3, which
 *        mbedTLS keeps as "A not set"). The group's id stays NONE; a group
 *        made here is freed here. Private keys come from esp_fill_random.
 *
 *        Keys on the wire are the shortest ones python-ecdsa and RFC 7748 use:
 *        a private key and a point as big-endian numbers (x25519: the 32-byte
 *        little-endian u of the RFC), a public key as raw X||Y with no 0x04.
 */
/* the legacy aes and ecp headers declare their functions only for private use */
#define MBEDTLS_ALLOW_PRIVATE_ACCESS

#include "addon_crypto.h"

#include <stdio.h>
#include <string.h>

#include "esp_random.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/private/bignum.h"
#include "mbedtls/private/ecp.h"

/* SEC 2 v1.0 section 2.2.1, curve secp160r1: checked digit by digit against
   python-ecdsa's ecdsa.curves.SECP160r1 and OpenSSL's explicit parameters */
#define S160_P  "ffffffffffffffffffffffffffffffff7fffffff"
#define S160_B  "1c97befc54bd7a8b65acf89f81d4d4adc565fa45"
#define S160_GX "4a96b5688ef573284664698968c38bb913cbfc82"
#define S160_GY "23a628553168947d59dcc912042351377ac5fb32"
#define S160_N  "0100000000000000000001f4c8f927aed3ca752257"

#define X25519_LEN 32
#define POINT_MAX  (1 + ADDON_CRYPTO_PUB_MAX)  /* 0x04 || X || Y */

typedef struct
{
    const char *name;
    size_t priv;
    size_t pub;
    size_t secret;
} curve_info_t;

static const curve_info_t CURVES[] =
{
    [ADDON_CURVE_SECP160R1] = { "secp160r1", 21, 40, 20 },
    [ADDON_CURVE_SECP256R1] = { "secp256r1", 32, 64, 32 },
    [ADDON_CURVE_X25519]    = { "x25519", 32, 32, 32 },
};

addon_curve_t addon_crypto_curve(const char *name)
{
    for (int i = 0; i < ADDON_CURVE_UNKNOWN; i++)
    {
        if (name != NULL && strcmp(name, CURVES[i].name) == 0)
        {
            return (addon_curve_t)i;
        }
    }

    return ADDON_CURVE_UNKNOWN;
}

const char *addon_crypto_curve_name(addon_curve_t c)
{
    return (c < ADDON_CURVE_UNKNOWN) ? CURVES[c].name : "";
}

size_t addon_crypto_priv_len(addon_curve_t c)
{
    return (c < ADDON_CURVE_UNKNOWN) ? CURVES[c].priv : 0;
}

size_t addon_crypto_pub_len(addon_curve_t c)
{
    return (c < ADDON_CURVE_UNKNOWN) ? CURVES[c].pub : 0;
}

size_t addon_crypto_secret_len(addon_curve_t c)
{
    return (c < ADDON_CURVE_UNKNOWN) ? CURVES[c].secret : 0;
}

bool addon_crypto_check_curve(const char *fn, const char *name, addon_curve_t *c,
                              char *why)
{
    *c = addon_crypto_curve(name);

    if (*c != ADDON_CURVE_UNKNOWN)
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN,
             "crypto.%s: curve is secp160r1, secp256r1 or x25519", fn);
    return false;
}

bool addon_crypto_check_priv(const char *fn, addon_curve_t c, size_t len, char *why)
{
    if (len == addon_crypto_priv_len(c))
    {
        return true;
    }

    snprintf(why, ADDON_CRYPTO_WHY_LEN, "crypto.%s: priv is %u bytes for %s", fn,
             (unsigned)addon_crypto_priv_len(c), addon_crypto_curve_name(c));
    return false;
}

/* ---- the groups ----------------------------------------------------------- */

static int rng(void *ctx, unsigned char *buf, size_t n)
{
    (void)ctx;
    esp_fill_random(buf, n);
    return 0;
}

/* secp160r1 by hand; the group is then freed like any other */
static int load_secp160r1(mbedtls_ecp_group *g)
{
    int r = mbedtls_mpi_read_string(&g->P, 16, S160_P);

    r = r ? r : mbedtls_mpi_read_string(&g->B, 16, S160_B);
    r = r ? r : mbedtls_mpi_read_string(&g->N, 16, S160_N);
    r = r ? r : mbedtls_ecp_point_read_string(&g->G, 16, S160_GX, S160_GY);

    if (r == 0)
    {
        g->pbits = mbedtls_mpi_bitlen(&g->P);
        g->nbits = mbedtls_mpi_bitlen(&g->N);
        /* A stays unset: mbedTLS reads that as a = -3 = p - 3 */
    }

    return r;
}

static int load_group(mbedtls_ecp_group *g, addon_curve_t c)
{
    switch (c)
    {
        case ADDON_CURVE_SECP160R1: return load_secp160r1(g);
        case ADDON_CURVE_SECP256R1:
            return mbedtls_ecp_group_load(g, MBEDTLS_ECP_DP_SECP256R1);
        case ADDON_CURVE_X25519:
            return mbedtls_ecp_group_load(g, MBEDTLS_ECP_DP_CURVE25519);
        default: return -1;
    }
}

/* the private key as the number mbedTLS multiplies by */
static int read_priv(mbedtls_mpi *d, addon_curve_t c, const uint8_t *priv)
{
    uint8_t t[X25519_LEN];
    int r;

    if (c != ADDON_CURVE_X25519)
    {
        return mbedtls_mpi_read_binary(d, priv, CURVES[c].priv);
    }

    /* RFC 7748 section 5: clear the low three bits and the top one, set the next */
    memcpy(t, priv, sizeof(t));
    t[0] &= 248;
    t[31] &= 127;
    t[31] |= 64;
    r = mbedtls_mpi_read_binary_le(d, t, sizeof(t));
    mbedtls_platform_zeroize(t, sizeof(t));
    return r;
}

/* the public key of @p pt into @p pub (raw X||Y; x25519 its u) */
static int write_pub(const mbedtls_ecp_group *g, addon_curve_t c,
                     const mbedtls_ecp_point *pt, uint8_t *pub)
{
    uint8_t t[POINT_MAX];
    size_t n = 0;
    int r = mbedtls_ecp_point_write_binary(g, pt, MBEDTLS_ECP_PF_UNCOMPRESSED, &n, t,
                                           sizeof(t));

    if (r == 0 && c == ADDON_CURVE_X25519 && n == CURVES[c].pub)
    {
        memcpy(pub, t, n);
    }
    else if (r == 0 && c != ADDON_CURVE_X25519 && n == 1 + CURVES[c].pub)
    {
        memcpy(pub, t + 1, CURVES[c].pub);
    }
    else
    {
        r = -1;
    }

    return r;
}

addon_crypto_rc_t addon_crypto_ecdh_pub(addon_curve_t c, const uint8_t *priv,
                                        uint8_t *pub)
{
    mbedtls_ecp_group g;
    mbedtls_ecp_point q;
    mbedtls_mpi d;
    addon_crypto_rc_t rc = ADDON_CRYPTO_FAIL;
    int r;

    if (c >= ADDON_CURVE_UNKNOWN)
    {
        return ADDON_CRYPTO_BAD_ARG;
    }

    mbedtls_ecp_group_init(&g);
    mbedtls_ecp_point_init(&q);
    mbedtls_mpi_init(&d);
    r = load_group(&g, c);
    r = r ? r : read_priv(&d, c, priv);

    if (r == 0)
    {
        r = mbedtls_ecp_mul(&g, &q, &d, &g.G, rng, NULL);

        if (r == MBEDTLS_ERR_ECP_INVALID_KEY)
        {
            rc = ADDON_CRYPTO_BAD_PRIV;
        }
        else if (r == 0 && write_pub(&g, c, &q, pub) == 0)
        {
            rc = ADDON_CRYPTO_OK;
        }
    }

    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&q);
    mbedtls_ecp_group_free(&g);
    return rc;
}

addon_crypto_rc_t addon_crypto_ecdh_keypair(addon_curve_t c, uint8_t *priv,
                                            uint8_t *pub)
{
    addon_crypto_rc_t rc = ADDON_CRYPTO_BAD_ARG;

    if (c == ADDON_CURVE_X25519)
    {
        esp_fill_random(priv, X25519_LEN);
        rc = ADDON_CRYPTO_OK;
    }
    else if (c < ADDON_CURVE_UNKNOWN)
    {
        mbedtls_ecp_group g;
        mbedtls_mpi d;

        mbedtls_ecp_group_init(&g);
        mbedtls_mpi_init(&d);
        /* 1 <= d < n, drawn again while it is not */
        rc = (load_group(&g, c) == 0 && mbedtls_ecp_gen_privkey(&g, &d, rng, NULL) == 0 &&
              mbedtls_mpi_write_binary(&d, priv, CURVES[c].priv) == 0)
             ? ADDON_CRYPTO_OK : ADDON_CRYPTO_FAIL;
        mbedtls_mpi_free(&d);
        mbedtls_ecp_group_free(&g);
    }

    if (rc == ADDON_CRYPTO_OK)
    {
        rc = addon_crypto_ecdh_pub(c, priv, pub);
    }

    if (rc != ADDON_CRYPTO_OK)
    {
        mbedtls_platform_zeroize(priv, addon_crypto_priv_len(c));
    }

    return rc;
}

/* the peer's key as a point of the group; the refusals are the nil reasons */
static addon_crypto_rc_t read_peer(const mbedtls_ecp_group *g, addon_curve_t c,
                                   const uint8_t *peer, size_t plen,
                                   mbedtls_ecp_point *pt)
{
    uint8_t t[POINT_MAX];
    size_t pub = CURVES[c].pub;

    if (plen == pub)
    {
        if (c != ADDON_CURVE_X25519)
        {
            t[0] = 0x04;
            memcpy(t + 1, peer, plen);
            plen++;
        }
        else
        {
            memcpy(t, peer, plen);
        }
    }
    else if (c != ADDON_CURVE_X25519 && plen == pub + 1 && peer[0] == 0x04)
    {
        memcpy(t, peer, plen);
    }
    else
    {
        return ADDON_CRYPTO_BAD_PEER_LEN;
    }

    if (mbedtls_ecp_point_read_binary(g, pt, t, plen) != 0)
    {
        return ADDON_CRYPTO_BAD_PEER;
    }

    if (mbedtls_ecp_check_pubkey(g, pt) != 0)
    {
        /* for x25519 every 32 bytes are a u: what mbedTLS refuses are the
           points of small order it knows by name */
        return (c == ADDON_CURVE_X25519) ? ADDON_CRYPTO_LOW_ORDER : ADDON_CRYPTO_BAD_PEER;
    }

    return ADDON_CRYPTO_OK;
}

/* the secret of d * p: the X coordinate, a field's width */
static addon_crypto_rc_t secret_of(mbedtls_ecp_group *g, addon_curve_t c,
                                   const mbedtls_mpi *d, const mbedtls_ecp_point *p,
                                   uint8_t *secret)
{
    mbedtls_ecp_point z;
    uint8_t t[POINT_MAX];
    uint8_t any = 0;
    addon_crypto_rc_t rc = ADDON_CRYPTO_FAIL;
    int r;

    mbedtls_ecp_point_init(&z);
    r = mbedtls_ecp_mul(g, &z, d, p, rng, NULL);

    if (r == MBEDTLS_ERR_ECP_INVALID_KEY)
    {
        rc = ADDON_CRYPTO_BAD_PRIV;
    }
    else if (r == 0 && mbedtls_ecp_is_zero(&z))
    {
        /* x25519: a point of small order multiplies to the point at infinity */
        rc = (c == ADDON_CURVE_X25519) ? ADDON_CRYPTO_LOW_ORDER : ADDON_CRYPTO_BAD_PEER;
    }
    else if (r == 0 && write_pub(g, c, &z, t) == 0)
    {
        /* X comes first in X||Y; x25519's u is all there is */
        for (size_t i = 0; i < CURVES[c].secret; i++)
        {
            any |= t[i];
        }

        rc = (c == ADDON_CURVE_X25519 && any == 0) ? ADDON_CRYPTO_LOW_ORDER
                                                    : ADDON_CRYPTO_OK;

        if (rc == ADDON_CRYPTO_OK)
        {
            memcpy(secret, t, CURVES[c].secret);
        }
    }

    mbedtls_platform_zeroize(t, sizeof(t));
    mbedtls_ecp_point_free(&z);
    return rc;
}

addon_crypto_rc_t addon_crypto_ecdh_shared(addon_curve_t c, const uint8_t *priv,
                                           const uint8_t *peer, size_t plen,
                                           uint8_t *secret)
{
    mbedtls_ecp_group g;
    mbedtls_ecp_point p;
    mbedtls_mpi d;
    addon_crypto_rc_t rc = ADDON_CRYPTO_FAIL;

    if (c >= ADDON_CURVE_UNKNOWN)
    {
        return ADDON_CRYPTO_BAD_ARG;
    }

    mbedtls_ecp_group_init(&g);
    mbedtls_ecp_point_init(&p);
    mbedtls_mpi_init(&d);

    if (load_group(&g, c) == 0 && read_priv(&d, c, priv) == 0)
    {
        rc = read_peer(&g, c, peer, plen, &p);

        if (rc == ADDON_CRYPTO_OK)
        {
            rc = secret_of(&g, c, &d, &p, secret);
        }
    }

    mbedtls_mpi_free(&d);
    mbedtls_ecp_point_free(&p);
    mbedtls_ecp_group_free(&g);
    return rc;
}
