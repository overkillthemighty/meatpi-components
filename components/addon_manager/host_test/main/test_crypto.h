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
 * @file test_crypto.h
 * @brief Helpers of the crypto tests (2026-12-31): hex in, bytes compared as hex.
 */
#pragma once

#include <stdint.h>
#include <string.h>

#include "unity.h"

/* hex text to bytes; returns the length */
static inline size_t th_unhex(const char *hex, uint8_t *out)
{
    size_t n = strlen(hex) / 2;

    for (size_t i = 0; i < n; i++)
    {
        unsigned v = 0;

        for (int j = 0; j < 2; j++)
        {
            char c = hex[2 * i + (size_t)j];

            v = v * 16 + (unsigned)((c <= '9') ? c - '0' : (c | 0x20) - 'a' + 10);
        }

        out[i] = (uint8_t)v;
    }

    return n;
}

/* @p got (n bytes) is the bytes of @p hex */
static inline void th_expect_hex(const char *hex, const uint8_t *got, size_t n)
{
    uint8_t want[512];
    size_t wn = th_unhex(hex, want);

    TEST_ASSERT_EQUAL_UINT32(wn, n);
    TEST_ASSERT_EQUAL_HEX8_ARRAY(want, got, n);
}
