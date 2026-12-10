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
 * @file mesh_link_report.h
 * @brief The telemetry frame: many values in ONE mesh packet (pure).
 *
 * When the Wi-Fi pipe is down, a report carries selected values to the
 * home side on Meshtastic's private port (256), where a decoder feeds the
 * same webhook the Wi-Fi path uses (research, 2026-12-09). The reference
 * codec is the Python tools/wican_mesh_frame.py; the host tests check these bytes
 * against it.
 *
 * Frame, little-endian: 'W' 1 | dictionary hash (2) | sequence (2) |
 * epoch (4) | flags (1; bit0 clock valid) | entries: id (1) + age (1,
 * minutes, 254 = 254+, 255 = unknown) + value (int16, or int32 for a /4
 * field) = round(x / resolution), halves away from zero. A value with no
 * reading is left out.
 *
 * Dictionary spec: comma-separated `NAME/resolution[/4]`, ids = positions;
 * its CRC-16/CCITT-FALSE (spaces removed) is the hash.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define ML_REP_MAX_FIELDS 40
#define ML_REP_NAME_MAX   32
#define ML_REP_HDR        11
#define ML_REP_MAGIC      0x57
#define ML_REP_VERSION    1
#define ML_PORT_PRIVATE   256    /* Meshtastic PortNum PRIVATE_APP */

typedef struct
{
    char    name[ML_REP_NAME_MAX];
    double  res;
    uint8_t size;                /* 2 or 4 */
} ml_rep_field_t;

typedef struct
{
    ml_rep_field_t f[ML_REP_MAX_FIELDS];
    uint8_t        n;
    uint16_t       hash;
} ml_rep_dict_t;

uint16_t ml_rep_crc16(const uint8_t *data, size_t len);

/** Parse a spec. false (and @p err) on a bad field, more than 40, a
 *  resolution <= 0, or a frame that could exceed @p max_payload bytes. */
bool ml_rep_parse(const char *spec, size_t max_payload, ml_rep_dict_t *d,
                  char *err, size_t err_len);

/** A value's reading: true with *value and *age_s (UINT32_MAX = unknown
 *  age); false = no reading, the field is left out. */
typedef bool (*ml_rep_get_t)(const char *name, double *value, uint32_t *age_s,
                             void *ctx);

/** Build one frame; returns its length, 0 when @p cap is too small. */
size_t ml_rep_build(const ml_rep_dict_t *d, uint16_t seq, uint32_t epoch,
                    uint8_t flags, ml_rep_get_t get, void *ctx, uint8_t *out,
                    size_t cap);

/** report_port rule (2026-12-10): 256..511 is the private range, but 257 is
 *  the assigned ATAK_FORWARDER. true + a sentence in @p err when refused. */
bool ml_report_port_refused(uint32_t port, char *err, size_t err_len);
