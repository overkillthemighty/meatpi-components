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
 * @file test_crypto_ecdh.c
 * @brief ECDH of the add-ons' crypto module (2026-12-31): known answers for
 *        secp160r1 and secp256r1 (generated with python-ecdsa 0.19.2: two fixed
 *        private keys, their public keys, the shared secret) and x25519 (RFC
 *        7748 section 6.1), the points that are refused, the private keys
 *        that are refused, fresh key pairs agreeing both ways, and the curve
 *        names and key sizes. secp160r1's group is loaded by hand (not an
 *        mbedTLS curve): the vectors, a private key of n - 1 (its public key
 *        is G with Y negated) and the refusals are what check it.
 */
#include <stdio.h>
#include <string.h>
#include <time.h>

#include "addon_crypto.h"
#include "test_crypto.h"

typedef struct
{
    addon_curve_t c;
    const char   *priv_a;
    const char   *pub_a;
    const char   *priv_b;
    const char   *pub_b;
    const char   *shared;
} vec_t;

static const vec_t VEC[] =
{
    { ADDON_CURVE_SECP160R1,
      "000123456789abcdef0123456789abcdef01234567",
      "68ee4248ea1955a7028f1b596ea4dddeac2f47dbf18f9dff29815544e631cbc0de471eb8c8a2370d",
      "00fedcba9876543210fedcba9876543210fedcba98",
      "59387ed7cb06a8b888459585789e7b8d4435d744b339b93ca73f1889f6e206ec067c45f1a30e867e",
      "8108724c0dbb465f5e2b65fd2be085c49e3c7401" },
    /* a = n - 1: its public key is G with Y negated, and the secret is X of B */
    { ADDON_CURVE_SECP160R1,
      "0100000000000000000001f4c8f927aed3ca752256",
      "4a96b5688ef573284664698968c38bb913cbfc82dc59d7aace976b82a62336edfbdcaec8053a04cd",
      "0000ff00ff00ff00ff00ff00ff00ff00ff00ff00ff",
      "ff141686c24b0981414a69fe698e112e05eba06a73f924c072a496239b23efcb626ad54c2c2d6b25",
      "ff141686c24b0981414a69fe698e112e05eba06a" },
    { ADDON_CURVE_SECP256R1,
      "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433",
      "dad0b65394221cf9b051e1feca5787d098dfe637fc90b9ef945d0c37725811805271a0461cdb8252"
      "d61f1c456fa3e59ab1f45b33accf5f58389e0577b8990bb3",
      "c6ef9c5d78ae012a011164acb397ce2088685d8f06bf9be0b7d4be0ab02d0b9d",
      "eceb44d5be4e4390dc33a1cd1162a50078930978a19b0bd2d37b010da2ce69f676c0184fa3ec18de"
      "468ee0a334336310eaaa858fc1476c89534a649090df178c",
      "16b6608292507c2c82cb452bd23f991acfc5a91979b7b55b5753711450bd0b0d" },
    /* RFC 7748 section 6.1 */
    { ADDON_CURVE_X25519,
      "77076d0a7318a57d3c16c17251b26645df4c2f87ebc0992ab177fba51db92c2a",
      "8520f0098930a754748b7ddcb43ef75a0dbf3a0d26381af4eba4a98eaa9b4e6a",
      "5dab087e624a8a4b79e17f8b83800ee66f3bb1292618b6fd1c2f8b27ff88e0eb",
      "de9edb7d7b7dc1b4d35b61c2ece435373f8343c85b78674dadfc7e146f882b4f",
      "4a5d9d5ba4ce2de1728e3bf480350f25e07e21c947d19e3376f09b3c1e161742" },
};

void test_ecdh_known_answers(void)
{
    for (size_t i = 0; i < sizeof(VEC) / sizeof(VEC[0]); i++)
    {
        const vec_t *v = &VEC[i];
        uint8_t pa[32];
        uint8_t pb[32];
        uint8_t pub[64];
        uint8_t peer[65];
        uint8_t s1[32];
        uint8_t s2[32];
        size_t pl = addon_crypto_pub_len(v->c);
        size_t sl = addon_crypto_secret_len(v->c);

        th_unhex(v->priv_a, pa);
        th_unhex(v->priv_b, pb);
        /* the public key of each private key */
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_ecdh_pub(v->c, pa, pub));
        th_expect_hex(v->pub_a, pub, pl);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_ecdh_pub(v->c, pb, pub));
        th_expect_hex(v->pub_b, pub, pl);
        /* the shared secret, both ways, and the same with the 0x04 form */
        th_unhex(v->pub_b, peer);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_ecdh_shared(v->c, pa, peer, pl, s1));
        th_expect_hex(v->shared, s1, sl);
        th_unhex(v->pub_a, peer);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_ecdh_shared(v->c, pb, peer, pl, s2));
        th_expect_hex(v->shared, s2, sl);

        if (v->c != ADDON_CURVE_X25519)
        {
            memmove(peer + 1, peer, pl);
            peer[0] = 0x04;
            memset(s2, 0, sizeof(s2));
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                                  addon_crypto_ecdh_shared(v->c, pb, peer, pl + 1, s2));
            th_expect_hex(v->shared, s2, sl);
        }
    }
}

void test_ecdh_sizes_and_names(void)
{
    TEST_ASSERT_EQUAL_UINT32(21, addon_crypto_priv_len(ADDON_CURVE_SECP160R1));
    TEST_ASSERT_EQUAL_UINT32(40, addon_crypto_pub_len(ADDON_CURVE_SECP160R1));
    TEST_ASSERT_EQUAL_UINT32(20, addon_crypto_secret_len(ADDON_CURVE_SECP160R1));
    TEST_ASSERT_EQUAL_UINT32(32, addon_crypto_priv_len(ADDON_CURVE_SECP256R1));
    TEST_ASSERT_EQUAL_UINT32(64, addon_crypto_pub_len(ADDON_CURVE_SECP256R1));
    TEST_ASSERT_EQUAL_UINT32(32, addon_crypto_secret_len(ADDON_CURVE_SECP256R1));
    TEST_ASSERT_EQUAL_UINT32(32, addon_crypto_priv_len(ADDON_CURVE_X25519));
    TEST_ASSERT_EQUAL_UINT32(32, addon_crypto_pub_len(ADDON_CURVE_X25519));
    TEST_ASSERT_EQUAL_UINT32(32, addon_crypto_secret_len(ADDON_CURVE_X25519));
    TEST_ASSERT_EQUAL_UINT32(0, addon_crypto_priv_len(ADDON_CURVE_UNKNOWN));

    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_SECP160R1, addon_crypto_curve("secp160r1"));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_SECP256R1, addon_crypto_curve("secp256r1"));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_X25519, addon_crypto_curve("x25519"));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_UNKNOWN, addon_crypto_curve("X25519"));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_UNKNOWN, addon_crypto_curve("secp256k1"));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_UNKNOWN, addon_crypto_curve("secp256r1 "));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_UNKNOWN, addon_crypto_curve(""));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_UNKNOWN, addon_crypto_curve(NULL));
    TEST_ASSERT_EQUAL_STRING("x25519", addon_crypto_curve_name(ADDON_CURVE_X25519));
    TEST_ASSERT_EQUAL_STRING("", addon_crypto_curve_name(ADDON_CURVE_UNKNOWN));
}

void test_ecdh_rule_sentences(void)
{
    char why[ADDON_CRYPTO_WHY_LEN];
    addon_curve_t c;

    TEST_ASSERT_TRUE(addon_crypto_check_curve("ecdh_keypair", "secp160r1", &c, why));
    TEST_ASSERT_EQUAL_INT(ADDON_CURVE_SECP160R1, c);
    TEST_ASSERT_FALSE(addon_crypto_check_curve("ecdh_keypair", "p256", &c, why));
    TEST_ASSERT_EQUAL_STRING("crypto.ecdh_keypair: curve is secp160r1, secp256r1 or x25519",
                             why);
    TEST_ASSERT_FALSE(addon_crypto_check_curve("ecdh_shared", "", &c, why));
    TEST_ASSERT_EQUAL_STRING("crypto.ecdh_shared: curve is secp160r1, secp256r1 or x25519",
                             why);

    TEST_ASSERT_TRUE(addon_crypto_check_priv("ecdh_shared", ADDON_CURVE_SECP160R1, 21, why));
    TEST_ASSERT_FALSE(addon_crypto_check_priv("ecdh_shared", ADDON_CURVE_SECP160R1, 20, why));
    TEST_ASSERT_EQUAL_STRING("crypto.ecdh_shared: priv is 21 bytes for secp160r1", why);
    TEST_ASSERT_FALSE(addon_crypto_check_priv("ecdh_shared", ADDON_CURVE_SECP256R1, 33, why));
    TEST_ASSERT_EQUAL_STRING("crypto.ecdh_shared: priv is 32 bytes for secp256r1", why);
    TEST_ASSERT_FALSE(addon_crypto_check_priv("ecdh_shared", ADDON_CURVE_X25519, 0, why));
    TEST_ASSERT_EQUAL_STRING("crypto.ecdh_shared: priv is 32 bytes for x25519", why);
}

void test_ecdh_peer_refusals(void)
{
    uint8_t priv[32];
    uint8_t peer[65];
    uint8_t secret[32];
    static const char *const PRIV[] =
    {
        "000123456789abcdef0123456789abcdef01234567",
        "c88f01f510d9ac3f70a292daa2316de544e9aab8afe84049c62a9c57862d1433",
    };

    for (int k = 0; k < 2; k++)
    {
        addon_curve_t c = (k == 0) ? ADDON_CURVE_SECP160R1 : ADDON_CURVE_SECP256R1;
        const vec_t *v = &VEC[(k == 0) ? 0 : 2];
        size_t pl = addon_crypto_pub_len(c);

        th_unhex(PRIV[k], priv);
        th_unhex(v->pub_b, peer);
        memset(secret, 0xab, sizeof(secret));
        /* each byte of Y changed: off the curve (a valid point stays valid in only
           one in 2^160, so a change anywhere is a refusal) */
        peer[pl - 1] ^= 0x01;
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER,
                              addon_crypto_ecdh_shared(c, priv, peer, pl, secret));
        peer[pl - 1] ^= 0x01;
        peer[pl / 2 + 3] ^= 0x80;
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER,
                              addon_crypto_ecdh_shared(c, priv, peer, pl, secret));
        peer[pl / 2 + 3] ^= 0x80;
        peer[2] ^= 0x10;                      /* X changed */
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER,
                              addon_crypto_ecdh_shared(c, priv, peer, pl, secret));
        peer[2] ^= 0x10;
        /* the secret is left as it was by every refusal */
        TEST_ASSERT_EQUAL_HEX8(0xab, secret[0]);
        TEST_ASSERT_EQUAL_HEX8(0xab, secret[addon_crypto_secret_len(c) - 1]);
        /* (0, 0) and X = Y = all ones (not below p) */
        memset(peer, 0, pl);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER,
                              addon_crypto_ecdh_shared(c, priv, peer, pl, secret));
        memset(peer, 0xff, pl);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER,
                              addon_crypto_ecdh_shared(c, priv, peer, pl, secret));
        /* a length no form has: 0, one short, one long without 0x04, 0x05 prefix */
        th_unhex(v->pub_b, peer);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                              addon_crypto_ecdh_shared(c, priv, peer, 0, secret));
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                              addon_crypto_ecdh_shared(c, priv, peer, pl - 1, secret));
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                              addon_crypto_ecdh_shared(c, priv, peer, pl + 2, secret));
        memmove(peer + 1, peer, pl);
        peer[0] = 0x05;
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                              addon_crypto_ecdh_shared(c, priv, peer, pl + 1, secret));
        peer[0] = 0x04;
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_ecdh_shared(c, priv, peer, pl + 1, secret));
    }
}

void test_ecdh_x25519_peer_refusals(void)
{
    uint8_t priv[32];
    uint8_t peer[33];
    uint8_t secret[32];

    th_unhex(VEC[3].priv_a, priv);
    memset(secret, 0xab, sizeof(secret));
    /* u = 0 and u = 1 have small order: the secret would be all zero */
    memset(peer, 0, sizeof(peer));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_LOW_ORDER,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer, 32, secret));
    peer[0] = 1;
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_LOW_ORDER,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer, 32, secret));
    TEST_ASSERT_EQUAL_HEX8(0xab, secret[0]);
    /* a length that is not 32 (the 0x04 form does not exist for x25519) */
    th_unhex(VEC[3].pub_b, peer + 1);
    peer[0] = 0x04;
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer, 33, secret));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer + 1, 31, secret));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PEER_LEN,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer + 1, 0, secret));
    /* the top bit of u is ignored (RFC 7748 section 5) */
    peer[32] |= 0x80;
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_ecdh_shared(ADDON_CURVE_X25519, priv, peer + 1, 32,
                                                   secret));
    th_expect_hex(VEC[3].shared, secret, 32);
}

void test_ecdh_priv_refusals(void)
{
    static const struct
    {
        addon_curve_t c;
        const char   *priv;
        bool          ok;
    } T[] =
    {
        { ADDON_CURVE_SECP160R1, "000000000000000000000000000000000000000000", false },
        { ADDON_CURVE_SECP160R1, "000000000000000000000000000000000000000001", true },
        { ADDON_CURVE_SECP160R1, "0100000000000000000001f4c8f927aed3ca752256", true },
        { ADDON_CURVE_SECP160R1, "0100000000000000000001f4c8f927aed3ca752257", false },
        { ADDON_CURVE_SECP160R1, "ffffffffffffffffffffffffffffffffffffffffff", false },
        { ADDON_CURVE_SECP256R1,
          "0000000000000000000000000000000000000000000000000000000000000000", false },
        { ADDON_CURVE_SECP256R1,
          "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632551", false },
        { ADDON_CURVE_SECP256R1,
          "ffffffff00000000ffffffffffffffffbce6faada7179e84f3b9cac2fc632550", true },
        { ADDON_CURVE_SECP256R1,
          "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", false },
        /* x25519 takes any 32 bytes: it clamps them */
        { ADDON_CURVE_X25519,
          "0000000000000000000000000000000000000000000000000000000000000000", true },
        { ADDON_CURVE_X25519,
          "ffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffffff", true },
    };
    uint8_t priv[32];
    uint8_t pub[64];
    uint8_t secret[32];
    uint8_t peer[64];

    for (size_t i = 0; i < sizeof(T) / sizeof(T[0]); i++)
    {
        addon_crypto_rc_t want = T[i].ok ? ADDON_CRYPTO_OK : ADDON_CRYPTO_BAD_PRIV;

        th_unhex(T[i].priv, priv);
        TEST_ASSERT_EQUAL_INT_MESSAGE(want, addon_crypto_ecdh_pub(T[i].c, priv, pub), T[i].priv);
        /* the same private key in a shared secret with a valid peer */
        th_unhex(VEC[(T[i].c == ADDON_CURVE_SECP160R1) ? 0
                 : (T[i].c == ADDON_CURVE_SECP256R1) ? 2 : 3].pub_b, peer);
        TEST_ASSERT_EQUAL_INT_MESSAGE(want,
                                      addon_crypto_ecdh_shared(T[i].c, priv, peer,
                                                               addon_crypto_pub_len(T[i].c),
                                                               secret), T[i].priv);
    }

    /* an unknown curve is a bad argument, not a crash */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_ecdh_pub(ADDON_CURVE_UNKNOWN, priv, pub));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_ecdh_shared(ADDON_CURVE_UNKNOWN, priv, peer, 32, secret));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_ecdh_keypair(ADDON_CURVE_UNKNOWN, priv, pub));
}

void test_ecdh_fresh_keypairs_agree(void)
{
    for (int c = 0; c < ADDON_CURVE_UNKNOWN; c++)
    {
        addon_curve_t cv = (addon_curve_t)c;
        size_t pl = addon_crypto_pub_len(cv);
        size_t sl = addon_crypto_secret_len(cv);
        uint8_t prev[ADDON_CRYPTO_PUB_MAX] = { 0 };

        for (int round = 0; round < 6; round++)
        {
            uint8_t pa[32];
            uint8_t pb[32];
            uint8_t ua[64];
            uint8_t ub[64];
            uint8_t again[64];
            uint8_t s1[32];
            uint8_t s2[32];

            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_ecdh_keypair(cv, pa, ua));
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_ecdh_keypair(cv, pb, ub));
            /* the public key is the one of the private key, and each pair is new */
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_ecdh_pub(cv, pa, again));
            TEST_ASSERT_EQUAL_HEX8_ARRAY(ua, again, pl);
            TEST_ASSERT_TRUE(memcmp(ua, ub, pl) != 0);
            TEST_ASSERT_TRUE(memcmp(ua, prev, pl) != 0);
            memcpy(prev, ua, pl);
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                                  addon_crypto_ecdh_shared(cv, pa, ub, pl, s1));
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                                  addon_crypto_ecdh_shared(cv, pb, ua, pl, s2));
            TEST_ASSERT_EQUAL_HEX8_ARRAY(s1, s2, sl);
        }
    }
}

/* the EcoFlow shape: secp160r1, key = secret[0..15], iv = md5(secret) */
void test_ecdh_ecoflow_round_trip(void)
{
    uint8_t pa[21];
    uint8_t pb[21];
    uint8_t ua[40];
    uint8_t ub[40];
    uint8_t s1[20];
    uint8_t s2[20];
    uint8_t iv[16];
    uint8_t ct[64];
    uint8_t pt[64];
    size_t n = 0;
    size_t m = 0;
    static const char MSG[] = "{\"cmd\":\"ac_on\"}";

    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_ecdh_keypair(ADDON_CURVE_SECP160R1, pa, ua));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_ecdh_keypair(ADDON_CURVE_SECP160R1, pb, ub));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_ecdh_shared(ADDON_CURVE_SECP160R1, pa, ub, 40, s1));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_ecdh_shared(ADDON_CURVE_SECP160R1, pb, ua, 40, s2));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(s1, s2, 20);
    TEST_ASSERT_TRUE(addon_crypto_md5(s1, 20, iv));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, s1, 16, iv, (const uint8_t *)MSG,
                                               sizeof(MSG) - 1, true, ct, sizeof(ct), &n));
    TEST_ASSERT_EQUAL_UINT32(16, n);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(false, s2, 16, iv, ct, n, true, pt,
                                               sizeof(pt), &m));
    TEST_ASSERT_EQUAL_UINT32(sizeof(MSG) - 1, m);
    TEST_ASSERT_EQUAL_MEMORY(MSG, pt, m);
}

/* measured, not asserted: the host's time for a key pair and a shared secret
   (the suite runs under the sanitizers, so these are an upper bound) */
void test_ecdh_timing_report(void)
{
    for (int c = 0; c < ADDON_CURVE_UNKNOWN; c++)
    {
        addon_curve_t cv = (addon_curve_t)c;
        uint8_t pa[32];
        uint8_t pb[32];
        uint8_t ua[64];
        uint8_t ub[64];
        uint8_t s[32];
        struct timespec t0;
        struct timespec t1;
        struct timespec t2;

        clock_gettime(CLOCK_MONOTONIC, &t0);

        for (int i = 0; i < 20; i++)
        {
            addon_crypto_ecdh_keypair(cv, pa, ua);
        }

        clock_gettime(CLOCK_MONOTONIC, &t1);
        addon_crypto_ecdh_keypair(cv, pb, ub);

        for (int i = 0; i < 20; i++)
        {
            TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                                  addon_crypto_ecdh_shared(cv, pa, ub,
                                                           addon_crypto_pub_len(cv), s));
        }

        clock_gettime(CLOCK_MONOTONIC, &t2);
        printf("crypto timing (host, sanitizers on) %s: keypair %.2f ms, shared %.2f ms\n",
               addon_crypto_curve_name(cv),
               ((t1.tv_sec - t0.tv_sec) * 1e3 + (t1.tv_nsec - t0.tv_nsec) / 1e6) / 20,
               ((t2.tv_sec - t1.tv_sec) * 1e3 + (t2.tv_nsec - t1.tv_nsec) / 1e6) / 20);
    }
}
