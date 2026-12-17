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
 * @file addon_lib.h
 * @brief The add-ons' generic helpers, their pure parts (addon_lib.c,
 *        addon_wire.c): checksums, the protobuf wire format, a
 *        constant-time compare, the audit rate. Every one bounded, none
 *        allocates, none trusts its input. Host-tested; the wire reader is
 *        fuzzed. The bindings that hand them to Berry are glue
 *        (addon_bind_lib.c, addon_bind_wire.c).
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/* ---- checksums (addon_lib.c) ------------------------------------------- */

#define ADDON_CRC_MAX       4096    /* bytes a call: crc(), sha256()      */
#define ADDON_RANDOM_MAX    256     /* random_bytes(n)                    */

typedef enum
{
    ADDON_CRC_CCITT16 = 0,      /* poly 0x1021, init 0xFFFF, MSB first    */
    ADDON_CRC_MODBUS16,         /* poly 0x8005 reflected, init 0xFFFF     */
    ADDON_CRC_CRC32,            /* IEEE 802.3, reflected, xorout ~0       */
    ADDON_CRC_UNKNOWN,
} addon_crc_kind_t;

/** "ccitt16", "modbus16" or "crc32"; ADDON_CRC_UNKNOWN otherwise. */
addon_crc_kind_t addon_crc_kind(const char *name);

/** The kind's start when no init is given: 0xFFFF for the 16-bit ones, 0
 *  for crc32 (the CRC of nothing). */
uint32_t addon_crc_init(addon_crc_kind_t kind);

/**
 * The CRC of @p len bytes, carried on from @p init: the CRC of what came
 * before (addon_crc_init() for a start), so crc(b, crc(a)) is the CRC of a
 * followed by b. An unknown kind gives 0.
 */
uint32_t addon_crc(addon_crc_kind_t kind, const uint8_t *data, size_t len,
                   uint32_t init);

/** Whether @p a and @p b hold the same bytes, in a time that depends on
 *  their lengths only. Different lengths: false (lengths are not secret). */
bool addon_ct_equal(const uint8_t *a, size_t alen, const uint8_t *b,
                    size_t blen);

/* ---- the audit rate (addon_lib.c) -------------------------------------- */

#define ADDON_AUDIT_EVERY_MS 10000  /* one record per add-on per 10 s     */

/** One audit() of an add-on at @p now_ms, its last record at *@p last_ms
 *  (0: none yet). true: it may file one now (*last_ms moves on); false:
 *  within 10 s of its last one, not filed. */
bool addon_audit_take(int64_t *last_ms, int64_t now_ms);

/** audit()'s record detail: "<what>: <detail>" (or <what> alone when
 *  @p detail is empty), cut to @p len. */
void addon_audit_detail(char *out, size_t len, const char *what,
                        const char *detail);

/* ---- the protobuf wire format (addon_wire.c) --------------------------- */

#define ADDON_WIRE_FIELDS_MAX 64    /* fields a call of wire.fields()     */
#define ADDON_WIRE_VARINT_MAX 10    /* bytes of a 64-bit varint           */

typedef enum
{
    ADDON_WT_VARINT = 0,
    ADDON_WT_FIXED64 = 1,
    ADDON_WT_LEN = 2,
    ADDON_WT_FIXED32 = 5,
} addon_wire_type_t;

typedef struct
{
    uint32_t field;             /* 1 to 2^29 - 1                          */
    uint8_t  wt;                /* addon_wire_type_t                      */
    uint64_t value;             /* VARINT, FIXED64, FIXED32               */
    uint32_t off;               /* LEN: its bytes, an offset into the     */
    uint32_t len;               /*      whole buffer, and their count     */
} addon_wire_field_t;

/**
 * The varint at *@p off of @p b (@p end bytes), at most 10 bytes, the 10th
 * no more than 1. true: its value in *@p out and *@p off past it; false
 * (nothing moved): cut short, too long, or past @p end.
 */
bool addon_wire_varint(const uint8_t *b, size_t end, size_t *off,
                       uint64_t *out);

/**
 * The fields of the message in bytes [@p off, @p off + @p len) of @p b
 * (@p size bytes in all), in order, into @p out (@p max at most). A
 * length-delimited field is not entered: its range is given, and a nested
 * message is read by calling again on it.
 * @return true and *@p n; false for a malformed message (a varint or a
 *         field cut short, a length past the end, field number 0 or past
 *         2^29 - 1, wire types 3 and 4 (groups), 6 and 7), a range outside
 *         the bytes, or more than @p max fields.
 */
bool addon_wire_fields(const uint8_t *b, size_t size, size_t off, size_t len,
                       addon_wire_field_t *out, size_t max, size_t *n);

/** @p v as a varint into @p out. @return its bytes (1 to 10). */
size_t addon_wire_put_varint(uint8_t out[ADDON_WIRE_VARINT_MAX], uint64_t v);

/** A field's tag (field << 3 | wt) as a varint. 0: a field number outside
 *  1 to 2^29 - 1, or a wire type that is not 0, 1, 2 or 5. */
size_t addon_wire_put_tag(uint8_t out[ADDON_WIRE_VARINT_MAX], uint32_t field,
                          uint8_t wt);
