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
 * @file test_crypto.c
 * @brief The add-ons' crypto module, its pure parts (2026-12-31), against known
 *        answers: MD5 (RFC 1321), SHA-256 (FIPS 180), HMAC-SHA-256 (RFC 4231
 *        cases 1, 2 and 6), HKDF (RFC 5869 cases 1 and 3), AES-128 and -256 in
 *        CBC (NIST SP 800-38A F.2), ECB (F.1) and CTR (F.5), PKCS7 on and off,
 *        every refusal, and the argument rules' exact sentences.
 */
#include <stdio.h>
#include <string.h>

#include "addon_crypto.h"
#include "test_crypto.h"

static void md5_of(const char *text, const char *hex)
{
    uint8_t d[16];

    TEST_ASSERT_TRUE(addon_crypto_md5((const uint8_t *)text, strlen(text), d));
    th_expect_hex(hex, d, sizeof(d));
}

void test_crypto_md5(void)
{
    md5_of("", "d41d8cd98f00b204e9800998ecf8427e");
    md5_of("a", "0cc175b9c0f1b6a831c399e269772661");
    md5_of("abc", "900150983cd24fb0d6963f7d28e17f72");
    md5_of("message digest", "f96b697d7cb7938d525a2f31aaf161d0");
    md5_of("abcdefghijklmnopqrstuvwxyz", "c3fcd3d76192e4007dfb496cca67e13b");
    md5_of("ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789",
           "d174ab98d277d9f5a5611c2c9f419d9f");
    md5_of("1234567890123456789012345678901234567890123456789012345678901234567890"
           "1234567890", "57edf4a22be3c955ac49da2e2107b67a");
}

static void sha_of(const char *text, const char *hex)
{
    uint8_t d[32];

    TEST_ASSERT_TRUE(addon_crypto_sha256((const uint8_t *)text, strlen(text), d));
    th_expect_hex(hex, d, sizeof(d));
}

void test_crypto_sha256(void)
{
    sha_of("", "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855");
    sha_of("abc", "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad");
    sha_of("abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq",
           "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1");
    sha_of("abcdefghbcdefghicdefghijdefghijkefghijklfghijklmghijklmnhijklmnoijklmnop"
           "jklmnopqklmnopqrlmnopqrsmnopqrstnopqrstu",
           "cf5b16a778af8380036ce59e7b0492370b249b11e8f07a51afac45037afee9d1");
}

static void hmac_of(const uint8_t *key, size_t klen, const char *data, const char *hex)
{
    uint8_t d[32];

    TEST_ASSERT_TRUE(addon_crypto_hmac_sha256(key, klen, (const uint8_t *)data,
                                              strlen(data), d));
    th_expect_hex(hex, d, sizeof(d));
}

void test_crypto_hmac_sha256(void)
{
    uint8_t key[131];

    /* RFC 4231 case 1 */
    memset(key, 0x0b, 20);
    hmac_of(key, 20, "Hi There",
            "b0344c61d8db38535ca8afceaf0bf12b881dc200c9833da726e9376c2e32cff7");
    /* case 2 */
    hmac_of((const uint8_t *)"Jefe", 4, "what do ya want for nothing?",
            "5bdcc146bf60754e6a042426089575c75a003f089d2739839dec58b964ec3843");
    /* case 6: a key longer than the block is hashed first */
    memset(key, 0xaa, sizeof(key));
    hmac_of(key, sizeof(key), "Test Using Larger Than Block-Size Key - Hash Key First",
            "60e431591ee0b67f0d8a26aacbf5b77f8e0bc6213728c5140546040f0ee37f54");
    /* an empty key and empty data are legal (the key is all zeros) */
    uint8_t zero[64] = { 0 };
    uint8_t a[32];
    uint8_t b[32];

    TEST_ASSERT_TRUE(addon_crypto_hmac_sha256(NULL, 0, NULL, 0, a));
    TEST_ASSERT_TRUE(addon_crypto_hmac_sha256(zero, sizeof(zero), NULL, 0, b));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(a, b, 32);
}

void test_crypto_hkdf_sha256(void)
{
    uint8_t ikm[22];
    uint8_t salt[13];
    uint8_t info[10];
    uint8_t okm[255];

    /* RFC 5869 case 1 */
    memset(ikm, 0x0b, sizeof(ikm));
    th_unhex("000102030405060708090a0b0c", salt);
    th_unhex("f0f1f2f3f4f5f6f7f8f9", info);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_hkdf_sha256(ikm, 22, salt, 13, info, 10, okm, 42));
    th_expect_hex("3cb25f25faacd57a90434f64d0362f2a2d2d0a90cf1a5a4c5db02d56ecc4c5bf"
                  "34007208d5b887185865", okm, 42);
    /* case 3: no salt, no info */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_hkdf_sha256(ikm, 22, NULL, 0, NULL, 0, okm, 42));
    th_expect_hex("8da4e775a563c18f715f802a063c5a31b8a11f5c5ee1879ec3454e5f3c738d2d"
                  "9d201395faa4b61a96c8", okm, 42);
    /* an empty salt is the same as none */
    uint8_t okm2[42];

    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_hkdf_sha256(ikm, 22, salt, 0, info, 0, okm2, 42));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(okm, okm2, 42);
    /* the bounds: 1 byte and 255 bytes (eight blocks, the last cut) */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_hkdf_sha256((const uint8_t *)"ik", 2,
                                                   (const uint8_t *)"s", 1,
                                                   (const uint8_t *)"i", 1, okm, 1));
    th_expect_hex("4b", okm, 1);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_hkdf_sha256((const uint8_t *)"ikm", 3,
                                                   (const uint8_t *)"salt", 4,
                                                   (const uint8_t *)"info", 4, okm, 255));
    TEST_ASSERT_EQUAL_HEX8(0x6d, okm[254]);
    TEST_ASSERT_EQUAL_HEX8(0xfe, okm[0]);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_hkdf_sha256(ikm, 22, salt, 13, info, 10, okm, 0));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_hkdf_sha256(ikm, 22, salt, 13, info, 10, okm, 256));
}

/* NIST SP 800-38A: the same four plain text blocks everywhere */
#define NIST_PT "6bc1bee22e409f96e93d7e117393172aae2d8a571e03ac9c9eb76fac45af8e51" \
                "30c81c46a35ce411e5fbc1191a0a52eff69f2445df4f9b17ad2b417be66c3710"
#define KEY128 "2b7e151628aed2a6abf7158809cf4f3c"
#define KEY256 "603deb1015ca71be2b73aef0857d77811f352c073b6108d72d9810a30914dff4"

static void cbc_nist(const char *key_hex, const char *iv_hex, const char *ct_hex)
{
    uint8_t key[32];
    uint8_t iv[16];
    uint8_t pt[64];
    uint8_t ct[64];
    uint8_t out[80];
    size_t klen = th_unhex(key_hex, key);
    size_t n = 0;

    th_unhex(iv_hex, iv);
    th_unhex(NIST_PT, pt);
    th_unhex(ct_hex, ct);
    /* no padding: exactly the NIST cipher text */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, key, klen, iv, pt, 64, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_UINT32(64, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ct, out, 64);
    /* the iv is not changed by the call */
    uint8_t iv2[16];

    th_unhex(iv_hex, iv2);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(iv2, iv, 16);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(false, key, klen, iv, ct, 64, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_UINT32(64, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pt, out, 64);
    /* with padding: the same 64 bytes, then one block of padding */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, key, klen, iv, pt, 64, true, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_UINT32(80, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(ct, out, 64);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(false, key, klen, iv, out, 80, true, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_UINT32(64, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pt, out, 64);
}

void test_crypto_aes_cbc_nist(void)
{
    /* F.2.1 / F.2.2 (AES-128) */
    cbc_nist(KEY128, "000102030405060708090a0b0c0d0e0f",
             "7649abac8119b246cee98e9b12e9197d5086cb9b507219ee95db113a917678b2"
             "73bed6b8e3c1743b7116e69e222295163ff1caa1681fac09120eca307586e1a7");
    /* F.2.5 / F.2.6 (AES-256) */
    cbc_nist(KEY256, "000102030405060708090a0b0c0d0e0f",
             "f58c4c04d6e5f1ba779eabfb5f7bfbd69cfc4e967edb808d679f777bc6702c7d"
             "39f23369a9d9bacfa530e26304231461b2eb05e2c39be9fcda6c19078c6a9d1b");
}

void test_crypto_aes_cbc_pkcs7(void)
{
    static const struct
    {
        size_t      len;
        const char *ct;
    } T[] =
    {
        { 0, "0a940bb5416ef045f1c39458c653ea5a" },
        { 3, "12502cb082a43c4b029bb67b4f00f5d7" },
        { 16, "d0099fe42960cdaf5d403bda2c731e2a8817a09fe96a5f2f6e4889e30118dc70" },
        { 31, "c6f2fc0cbd6cc2c024736d3b32d5352ba593c109deffc594e652ef436636ab43" },
    };
    uint8_t key[16];
    uint8_t iv[16];
    uint8_t pt[64];
    uint8_t out[96];
    uint8_t back[96];
    size_t n = 0;

    for (int i = 0; i < 16; i++)
    {
        key[i] = (uint8_t)i;
        iv[i] = (uint8_t)(16 + i);
    }

    for (size_t t = 0; t < sizeof(T) / sizeof(T[0]); t++)
    {
        memset(pt, (T[t].len == 3) ? 0 : (T[t].len == 16 ? 'A' : 'B'), sizeof(pt));

        if (T[t].len == 3)
        {
            memcpy(pt, "abc", 3);
        }

        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_aes_cbc(true, key, 16, iv, pt, T[t].len, true,
                                                   out, sizeof(out), &n));
        th_expect_hex(T[t].ct, out, n);
        TEST_ASSERT_EQUAL_UINT32((T[t].len / 16 + 1) * 16, n);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_aes_cbc(false, key, 16, iv, out, n, true, back,
                                                   sizeof(back), &n));
        TEST_ASSERT_EQUAL_UINT32(T[t].len, n);
        if (n > 0)
        {
            TEST_ASSERT_EQUAL_MEMORY(pt, back, n);
        }
    }

    /* every length from 0 to 48 round trips, with a 32-byte key */
    uint8_t key32[32];

    memset(key32, 0x5a, sizeof(key32));

    for (size_t len = 0; len <= 48; len++)
    {
        for (size_t i = 0; i < len; i++)
        {
            pt[i] = (uint8_t)(i * 7 + 1);
        }

        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_aes_cbc(true, key32, 32, iv, pt, len, true, out,
                                                   sizeof(out), &n));
        TEST_ASSERT_EQUAL_UINT32((len / 16 + 1) * 16, n);
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_aes_cbc(false, key32, 32, iv, out, n, true, back,
                                                   sizeof(back), &n));
        TEST_ASSERT_EQUAL_UINT32(len, n);
        if (len > 0)
        {
            TEST_ASSERT_EQUAL_MEMORY(pt, back, len);
        }
    }
}

void test_crypto_aes_cbc_bad_padding_is_a_refusal(void)
{
    uint8_t key[16] = { 1, 2, 3 };
    uint8_t iv[16] = { 9 };
    uint8_t out[64];
    uint8_t back[64];
    size_t n = 99;

    /* a block that decrypts to 16 bytes of 0x00, 0x11, ... and a wrong inner byte */
    static const uint8_t LAST[][16] =
    {
        { 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0 },         /* pad 0   */
        { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 0x11 },       /* pad 17  */
        { 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 9, 3, 3 },         /* 3 and 9 */
        { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 3, 3 },         /* 3 wanted */
        { 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 1, 4, 4, 4, 3 },         /* one short */
        { 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff, 0xff,
          0xff, 0xff, 0xff, 0xff },
    };

    for (size_t t = 0; t < sizeof(LAST) / sizeof(LAST[0]); t++)
    {
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                              addon_crypto_aes_cbc(true, key, 16, iv, LAST[t], 16, false,
                                                   out, sizeof(out), &n));
        n = 99;
        memset(back, 0xee, sizeof(back));
        TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PAD,
                              addon_crypto_aes_cbc(false, key, 16, iv, out, 16, true, back,
                                                   sizeof(back), &n));
        TEST_ASSERT_EQUAL_UINT32(0, n);

        /* the plain text it produced is wiped, not left for the caller */
        for (size_t i = 0; i < 16; i++)
        {
            TEST_ASSERT_EQUAL_HEX8(0, back[i]);
        }
    }

    /* not whole blocks, and nothing at all, with padding: the same nil */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PAD,
                          addon_crypto_aes_cbc(false, key, 16, iv, out, 15, true, back,
                                               sizeof(back), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PAD,
                          addon_crypto_aes_cbc(false, key, 16, iv, out, 17, true, back,
                                               sizeof(back), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_PAD,
                          addon_crypto_aes_cbc(false, key, 16, iv, out, 0, true, back,
                                               sizeof(back), &n));
    /* a whole block of 0x10 is a full block of padding: an empty text */
    static const uint8_t FULL[16] = { 16, 16, 16, 16, 16, 16, 16, 16,
                                      16, 16, 16, 16, 16, 16, 16, 16 };

    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, key, 16, iv, FULL, 16, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(false, key, 16, iv, out, 16, true, back,
                                               sizeof(back), &n));
    TEST_ASSERT_EQUAL_UINT32(0, n);
}

void test_crypto_aes_cbc_sizes(void)
{
    uint8_t key[32] = { 0 };
    uint8_t iv[16] = { 0 };
    uint8_t in[40] = { 0 };
    uint8_t out[64];
    size_t n = 99;

    /* without pad a length that is not a multiple of 16 is not done */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_aes_cbc(true, key, 16, iv, in, 15, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_aes_cbc(false, key, 16, iv, in, 20, false, out,
                                               sizeof(out), &n));
    /* nothing is nothing */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, key, 16, iv, in, 0, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_UINT32(0, n);
    /* a key of 24 or 0 bytes, an output too small */
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_aes_cbc(true, key, 24, iv, in, 16, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_aes_cbc(true, key, 0, iv, in, 16, false, out,
                                               sizeof(out), &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG,
                          addon_crypto_aes_cbc(true, key, 16, iv, in, 16, true, out, 31, &n));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK,
                          addon_crypto_aes_cbc(true, key, 16, iv, in, 16, true, out, 32, &n));
    TEST_ASSERT_EQUAL_UINT32(32, n);
}

void test_crypto_aes_ecb(void)
{
    uint8_t key[32];
    uint8_t pt[16];
    uint8_t out[16];
    uint8_t back[16];

    /* NIST SP 800-38A F.1.1 block 1 (AES-128) and F.1.5 block 1 (AES-256) */
    th_unhex("6bc1bee22e409f96e93d7e117393172a", pt);
    th_unhex(KEY128, key);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ecb(true, key, 16, pt, out));
    th_expect_hex("3ad77bb40d7a3660a89ecaf32466ef97", out, 16);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ecb(false, key, 16, out, back));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pt, back, 16);
    th_unhex(KEY256, key);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ecb(true, key, 32, pt, out));
    th_expect_hex("f3eed1bdb5d2a03c064b5a7e3db181f8", out, 16);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ecb(false, key, 32, out, back));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pt, back, 16);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG, addon_crypto_aes_ecb(true, key, 20, pt, out));
}

void test_crypto_aes_ctr(void)
{
    uint8_t key[32];
    uint8_t nonce[16];
    uint8_t pt[64];
    uint8_t out[64];
    uint8_t back[64];

    th_unhex(NIST_PT, pt);
    /* F.5.1: the counter carries out of its last byte into the next */
    th_unhex(KEY128, key);
    th_unhex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", nonce);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ctr(key, 16, nonce, pt, 64, out));
    th_expect_hex("874d6191b620e3261bef6864990db6ce9806f66b7970fdff8617187bb9fffdff"
                  "5ae4df3edbd5d35e5b4f09020db03eab1e031dda2fbe03d1792170a0f3009cee",
                  out, 64);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ctr(key, 16, nonce, out, 64, back));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(pt, back, 64);
    /* the call does not change the nonce, and a cut length is a prefix */
    th_expect_hex("f0f1f2f3f4f5f6f7f8f9fafbfcfdfeff", nonce, 16);
    memset(back, 0, sizeof(back));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ctr(key, 16, nonce, pt, 20, back));
    TEST_ASSERT_EQUAL_HEX8_ARRAY(out, back, 20);
    TEST_ASSERT_EQUAL_HEX8(0, back[20]);
    /* F.5.5 (AES-256) */
    th_unhex(KEY256, key);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ctr(key, 32, nonce, pt, 64, out));
    th_expect_hex("601ec313775789a5b7a7f504bbf3d228f443e3ca4d62b59aca84e990cacaf5c5"
                  "2b0930daa23de94ce87017ba2d84988ddfc9c58db67aada613c2dd08457941a6",
                  out, 64);
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_BAD_ARG, addon_crypto_aes_ctr(key, 17, nonce, pt, 4, out));
    TEST_ASSERT_EQUAL_INT(ADDON_CRYPTO_OK, addon_crypto_aes_ctr(key, 32, nonce, pt, 0, out));
}

void test_crypto_rule_sentences(void)
{
    char why[ADDON_CRYPTO_WHY_LEN];

    TEST_ASSERT_TRUE(addon_crypto_check_input("md5", 4096, why));
    TEST_ASSERT_FALSE(addon_crypto_check_input("md5", 4097, why));
    TEST_ASSERT_EQUAL_STRING("crypto.md5: 4096 bytes a call at most", why);

    TEST_ASSERT_TRUE(addon_crypto_check_key("aes_ctr", 16, why));
    TEST_ASSERT_TRUE(addon_crypto_check_key("aes_ctr", 32, why));
    TEST_ASSERT_FALSE(addon_crypto_check_key("aes_ctr", 24, why));
    TEST_ASSERT_EQUAL_STRING("crypto.aes_ctr: key is 16 or 32 bytes", why);
    TEST_ASSERT_FALSE(addon_crypto_check_key("aes_ctr", 0, why));
    TEST_ASSERT_FALSE(addon_crypto_check_key("aes_ctr", 33, why));

    TEST_ASSERT_TRUE(addon_crypto_check_exact("aes_cbc_encrypt", "iv", 16, 16, why));
    TEST_ASSERT_FALSE(addon_crypto_check_exact("aes_cbc_encrypt", "iv", 15, 16, why));
    TEST_ASSERT_EQUAL_STRING("crypto.aes_cbc_encrypt: iv is 16 bytes", why);
    TEST_ASSERT_FALSE(addon_crypto_check_exact("aes_ecb_decrypt", "block", 17, 16, why));
    TEST_ASSERT_EQUAL_STRING("crypto.aes_ecb_decrypt: block is 16 bytes", why);
    TEST_ASSERT_FALSE(addon_crypto_check_exact("aes_ctr", "nonce", 0, 16, why));
    TEST_ASSERT_EQUAL_STRING("crypto.aes_ctr: nonce is 16 bytes", why);

    TEST_ASSERT_TRUE(addon_crypto_check_cbc("aes_cbc_encrypt", 7, true, why));
    TEST_ASSERT_TRUE(addon_crypto_check_cbc("aes_cbc_encrypt", 32, false, why));
    TEST_ASSERT_TRUE(addon_crypto_check_cbc("aes_cbc_encrypt", 0, false, why));
    TEST_ASSERT_FALSE(addon_crypto_check_cbc("aes_cbc_decrypt", 17, false, why));
    TEST_ASSERT_EQUAL_STRING("crypto.aes_cbc_decrypt: data is a multiple of 16 bytes "
                             "without pad", why);

    TEST_ASSERT_TRUE(addon_crypto_check_range("random", "n", 1, 1, 256, why));
    TEST_ASSERT_TRUE(addon_crypto_check_range("random", "n", 256, 1, 256, why));
    TEST_ASSERT_FALSE(addon_crypto_check_range("random", "n", 0, 1, 256, why));
    TEST_ASSERT_EQUAL_STRING("crypto.random: n is 1 to 256", why);
    TEST_ASSERT_FALSE(addon_crypto_check_range("random", "n", 257, 1, 256, why));
    TEST_ASSERT_FALSE(addon_crypto_check_range("hkdf_sha256", "len", 256, 1, 255, why));
    TEST_ASSERT_EQUAL_STRING("crypto.hkdf_sha256: len is 1 to 255", why);
    TEST_ASSERT_FALSE(addon_crypto_check_range("hkdf_sha256", "len", -1, 1, 255, why));

    /* the nil texts */
    TEST_ASSERT_EQUAL_STRING("bad padding", addon_crypto_rc_text(ADDON_CRYPTO_BAD_PAD));
    TEST_ASSERT_EQUAL_STRING("peer key has the wrong length",
                             addon_crypto_rc_text(ADDON_CRYPTO_BAD_PEER_LEN));
    TEST_ASSERT_EQUAL_STRING("peer key is not on the curve",
                             addon_crypto_rc_text(ADDON_CRYPTO_BAD_PEER));
    TEST_ASSERT_EQUAL_STRING("peer key is a low-order point",
                             addon_crypto_rc_text(ADDON_CRYPTO_LOW_ORDER));
    TEST_ASSERT_EQUAL_STRING("", addon_crypto_rc_text(ADDON_CRYPTO_OK));
}
