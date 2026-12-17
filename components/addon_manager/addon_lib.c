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
 * @file addon_lib.c
 * @brief PURE: the add-ons' checksums, the constant-time compare and the
 *        audit rate. Host-tested.
 */
#include "addon_lib.h"

#include <errno.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

addon_crc_kind_t addon_crc_kind(const char *name)
{
    if (name == NULL)
    {
        return ADDON_CRC_UNKNOWN;
    }

    if (strcmp(name, "ccitt16") == 0)
    {
        return ADDON_CRC_CCITT16;
    }

    if (strcmp(name, "modbus16") == 0)
    {
        return ADDON_CRC_MODBUS16;
    }

    return (strcmp(name, "crc32") == 0) ? ADDON_CRC_CRC32 : ADDON_CRC_UNKNOWN;
}

uint32_t addon_crc_init(addon_crc_kind_t kind)
{
    return (kind == ADDON_CRC_CRC32) ? 0u : 0xFFFFu;
}

static uint32_t crc_ccitt16(const uint8_t *d, size_t len, uint32_t init)
{
    uint16_t crc = (uint16_t)init;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= (uint16_t)((uint16_t)d[i] << 8);

        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 0x8000u) ? (uint16_t)((crc << 1) ^ 0x1021u)
                                  : (uint16_t)(crc << 1);
        }
    }

    return crc;
}

static uint32_t crc_modbus16(const uint8_t *d, size_t len, uint32_t init)
{
    uint16_t crc = (uint16_t)init;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= d[i];

        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 1u) ? (uint16_t)((crc >> 1) ^ 0xA001u)
                             : (uint16_t)(crc >> 1);
        }
    }

    return crc;
}

static uint32_t crc_crc32(const uint8_t *d, size_t len, uint32_t init)
{
    uint32_t crc = ~init;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= d[i];

        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 1u) ? (crc >> 1) ^ 0xEDB88320u : (crc >> 1);
        }
    }

    return ~crc;
}

uint32_t addon_crc(addon_crc_kind_t kind, const uint8_t *data, size_t len,
                   uint32_t init)
{
    if (data == NULL)
    {
        len = 0;
    }

    switch (kind)
    {
        case ADDON_CRC_CCITT16:
            return crc_ccitt16(data, len, init);

        case ADDON_CRC_MODBUS16:
            return crc_modbus16(data, len, init);

        case ADDON_CRC_CRC32:
            return crc_crc32(data, len, init);

        default:
            return 0;
    }
}

bool addon_ct_equal(const uint8_t *a, size_t alen, const uint8_t *b,
                    size_t blen)
{
    if (a == NULL || b == NULL || alen != blen)
    {
        return false;
    }

    volatile uint8_t diff = 0;

    for (size_t i = 0; i < alen; i++)
    {
        diff |= (uint8_t)(a[i] ^ b[i]);
    }

    return diff == 0;
}

bool addon_audit_take(int64_t *last_ms, int64_t now_ms)
{
    if (*last_ms != 0 && now_ms - *last_ms < ADDON_AUDIT_EVERY_MS)
    {
        return false;
    }

    *last_ms = (now_ms != 0) ? now_ms : 1;
    return true;
}

void addon_audit_detail(char *out, size_t len, const char *what,
                        const char *detail)
{
    if (out == NULL || len == 0)
    {
        return;
    }

    bool has_detail = detail != NULL && detail[0] != '\0';

    (void)snprintf(out, len, "%s%s%s", what ? what : "",
                   has_detail ? ": " : "", has_detail ? detail : "");
}

/* JSON's number: -?(0|[1-9][0-9]*)(.[0-9]+)?([eE][+-]?[0-9]+)? */
static bool json_number(const char *t, bool *whole)
{
    const char *p = t;

    *whole = true;
    p += (*p == '-');

    if (*p == '0')
    {
        p++;
    }
    else if (*p >= '1' && *p <= '9')
    {
        while (*p >= '0' && *p <= '9')
        {
            p++;
        }
    }
    else
    {
        return false;
    }

    if (*p == '.')
    {
        *whole = false;
        p++;

        if (!(*p >= '0' && *p <= '9'))
        {
            return false;
        }

        while (*p >= '0' && *p <= '9')
        {
            p++;
        }
    }

    if (*p == 'e' || *p == 'E')
    {
        *whole = false;
        p++;
        p += (*p == '+' || *p == '-');

        if (!(*p >= '0' && *p <= '9'))
        {
            return false;
        }

        while (*p >= '0' && *p <= '9')
        {
            p++;
        }
    }

    return *p == '\0';
}

addon_text_kind_t addon_text_number(const char *text, int64_t *i, double *f)
{
    bool whole;

    if (text == NULL || !json_number(text, &whole))
    {
        return ADDON_TEXT_STRING;
    }

    if (whole)
    {
        char *end = NULL;
        long long v;

        errno = 0;
        v = strtoll(text, &end, 10);

        if (errno == 0 && end != NULL && *end == '\0')
        {
            *i = (int64_t)v;
            return ADDON_TEXT_INT;
        }
    }

    double d = strtod(text, NULL);

    if (!isfinite(d))
    {
        return ADDON_TEXT_STRING;
    }

    *f = d;
    return ADDON_TEXT_REAL;
}

bool addon_name_in_space(const char *name, const char *id)
{
    size_t n = (id != NULL) ? strlen(id) : 0;

    return name != NULL && n > 0 && strncmp(name, id, n) == 0 &&
           name[n] == '.';
}
