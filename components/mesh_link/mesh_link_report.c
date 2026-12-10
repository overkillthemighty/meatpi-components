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
 * @file mesh_link_report.c
 * @brief The telemetry frame codec, WiCAN side (pure, host-tested).
 */
#include "mesh_link_report.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

uint16_t ml_rep_crc16(const uint8_t *data, size_t len)
{
    uint16_t crc = 0xFFFF;

    for (size_t i = 0; i < len; i++)
    {
        crc ^= (uint16_t)(data[i] << 8);
        for (int b = 0; b < 8; b++)
        {
            crc = (crc & 0x8000) ? (uint16_t)((crc << 1) ^ 0x1021)
                                 : (uint16_t)(crc << 1);
        }
    }
    return crc;
}

bool ml_rep_parse(const char *spec, size_t max_payload, ml_rep_dict_t *d,
                  char *err, size_t err_len)
{
    /* static, not a 1.7 KB stack frame: parsing happens only in the
     * settings validate/apply passes, which the manager serializes */
    static char buf[ML_REP_MAX_FIELDS * (ML_REP_NAME_MAX + 12)];
    size_t n = 0;
    size_t worst = ML_REP_HDR;

    memset(d, 0, sizeof(*d));
    if (spec == NULL)
    {
        snprintf(err, err_len, "no spec");
        return false;
    }
    for (const char *p = spec; *p; p++)              /* spaces removed */
    {
        if (*p != ' ' && n + 1 < sizeof(buf))
        {
            buf[n++] = *p;
        }
    }
    buf[n] = '\0';
    d->hash = ml_rep_crc16((const uint8_t *)buf, n);
    if (n == 0)
    {
        return true;                                  /* an empty report */
    }

    char *save = NULL;
    for (char *item = strtok_r(buf, ",", &save); item != NULL;
         item = strtok_r(NULL, ",", &save))
    {
        if (d->n >= ML_REP_MAX_FIELDS)
        {
            snprintf(err, err_len, "more than %d fields", ML_REP_MAX_FIELDS);
            return false;
        }
        char *s1 = strchr(item, '/');
        char *s2 = (s1 != NULL) ? strchr(s1 + 1, '/') : NULL;
        if (s1 == NULL || s1 == item || (size_t)(s1 - item) >= ML_REP_NAME_MAX)
        {
            snprintf(err, err_len, "field %d: NAME/resolution[/4]", d->n + 1);
            return false;
        }
        ml_rep_field_t *f = &d->f[d->n];
        memcpy(f->name, item, (size_t)(s1 - item));
        f->name[s1 - item] = '\0';
        if (s2 != NULL)
        {
            *s2 = '\0';
        }
        char *end = NULL;
        f->res = strtod(s1 + 1, &end);
        if (end == s1 + 1 || *end != '\0' || !(f->res > 0.0))
        {
            snprintf(err, err_len, "%s: resolution must be > 0", f->name);
            return false;
        }
        f->size = 2;
        if (s2 != NULL)
        {
            if (strcmp(s2 + 1, "4") != 0)
            {
                snprintf(err, err_len, "%s: size suffix is /4", f->name);
                return false;
            }
            f->size = 4;
        }
        worst += 2 + f->size;
        d->n++;
    }
    if (worst > max_payload)
    {
        snprintf(err, err_len, "%u fields need up to %u bytes, one packet "
                 "holds %u", d->n, (unsigned)worst, (unsigned)max_payload);
        return false;
    }
    return true;
}

static void put16(uint8_t *p, uint16_t v)
{
    p[0] = (uint8_t)v;
    p[1] = (uint8_t)(v >> 8);
}

static void put32(uint8_t *p, uint32_t v)
{
    for (int i = 0; i < 4; i++)
    {
        p[i] = (uint8_t)(v >> (8 * i));
    }
}

size_t ml_rep_build(const ml_rep_dict_t *d, uint16_t seq, uint32_t epoch,
                    uint8_t flags, ml_rep_get_t get, void *ctx, uint8_t *out,
                    size_t cap)
{
    if (cap < ML_REP_HDR || out == NULL)
    {
        return 0;
    }
    out[0] = ML_REP_MAGIC;
    out[1] = ML_REP_VERSION;
    put16(out + 2, d->hash);
    put16(out + 4, seq);
    put32(out + 6, epoch);
    out[10] = flags;

    size_t at = ML_REP_HDR;
    for (uint8_t i = 0; i < d->n; i++)
    {
        const ml_rep_field_t *f = &d->f[i];
        double v = 0;
        uint32_t age_s = 0;

        /* v - v is NaN for NaN and the infinities: not a reading */
        if (get == NULL || !get(f->name, &v, &age_s, ctx) || !(v - v == 0.0))
        {
            continue;
        }
        if (at + 2 + f->size > cap)
        {
            return 0;
        }

        /* clamp, then round halves away from zero (no libm: +-0.5 and a
         * truncating cast, exact inside the clamped range) */
        double q = v / f->res;
        double lim = (f->size == 2) ? 32767.0 : 2147483647.0;
        q = (q > lim) ? lim : ((q < -lim) ? -lim : q);
        int64_t r = (int64_t)(q + ((q >= 0.0) ? 0.5 : -0.5));
        r = (r > (int64_t)lim) ? (int64_t)lim : r;

        out[at++] = i;
        out[at++] = (age_s == UINT32_MAX) ? 255
                    : (age_s / 60 >= 254) ? 254 : (uint8_t)(age_s / 60);
        if (f->size == 2)
        {
            put16(out + at, (uint16_t)(int16_t)r);
        }
        else
        {
            put32(out + at, (uint32_t)(int32_t)r);
        }
        at += f->size;
    }
    return at;
}

bool ml_report_port_refused(uint32_t port, char *err, size_t err_len)
{
    if (port != 257)
    {
        return false;
    }
    snprintf(err, err_len, "report_port 257 is Meshtastic's ATAK_FORWARDER; "
             "use 256 (PRIVATE_APP) or 258 to 511");
    return true;
}
