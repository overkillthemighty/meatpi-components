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
 * @file addon_wca_core.c
 * @brief The .wca package reader (2026-12-29, pure, host tested): a
 *        streaming ustar parser fed in any chunk size, the refusal
 *        sentences and the firmware version check. The files it accepts
 *        are manifest.json (first), ui.json and .be files, in one flat
 *        folder; everything else is refused (default deny). The device's
 *        own data (kv.json, the `disabled` flag) can never arrive in a
 *        package. See README.md "Installing a package (.wca)".
 */
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

#define BLOCK 512

/* every refusal's sentence, word for word (the printf blanks: see the
   enum's comments) */
static const char *const TEXT[ADDON_WCA_E_COUNT] =
{
    [ADDON_WCA_OK] = "",
    [ADDON_WCA_E_ARCHIVE] =
        "the package is not a .wca file (a tar archive in ustar format)",
    [ADDON_WCA_E_NOT_PLAIN] =
        "the package holds something other than plain files (folders, links "
        "and extended headers are not allowed)",
    [ADDON_WCA_E_NOT_TOP] =
        "the package's files must sit at its top level, without folders",
    [ADDON_WCA_E_NAME] =
        "the package holds a file an add-on cannot have: %s (allowed: "
        "manifest.json, ui.json and .be files)",
    [ADDON_WCA_E_FIRST] = "manifest.json must be the first file of the package",
    [ADDON_WCA_E_DUPLICATE] = "the package holds %s twice",
    [ADDON_WCA_E_TOO_MANY] = "the package holds more than 32 files",
    [ADDON_WCA_E_MANIFEST_BIG] = "manifest.json is larger than 4 KB",
    [ADDON_WCA_E_UI_BIG] = ADDON_ERR_UI_BIG,
    [ADDON_WCA_E_SRC_BIG] =
        "the add-on's .be files together are larger than 96 KB",
    [ADDON_WCA_E_TRUNCATED] = "the package ends in the middle of a file",
    [ADDON_WCA_E_NO_MAIN] = "the package has no %s (the manifest's main file)",
    [ADDON_WCA_E_FW_NEEDS] = "this add-on needs firmware %s; this unit runs %s",
    [ADDON_WCA_E_FW_FORM] = "the manifest's firmware must be empty or >=X.Y.Z",
};

const char *addon_wca_text(addon_wca_err_t e, const char *a, const char *b,
                           char *buf, size_t cap)
{
    if ((unsigned)e >= ADDON_WCA_E_COUNT)
    {
        e = ADDON_WCA_E_ARCHIVE;
    }

    /* a format with fewer blanks than arguments is fine */
    (void)snprintf(buf, cap, TEXT[e], (a != NULL) ? a : "",
                   (b != NULL) ? b : "");
    return buf;
}

static const char *fail(addon_wca_t *w, addon_wca_err_t e, const char *a)
{
    w->failed = addon_wca_text(e, a, NULL, w->msg, sizeof(w->msg));
    return w->failed;
}

void addon_wca_init(addon_wca_t *w, size_t ui_max)
{
    memset(w, 0, sizeof(*w));
    w->ui_max = ui_max;
}

const char *addon_wca_manifest(const addon_wca_t *w, size_t *len)
{
    if (len != NULL)
    {
        *len = w->mlen;
    }

    return w->manifest;
}

/* ---- the header ------------------------------------------------------- */

static bool all_zero(const uint8_t *p, size_t n)
{
    for (size_t i = 0; i < n; i++)
    {
        if (p[i] != 0)
        {
            return false;
        }
    }

    return true;
}

/* an octal field (leading spaces, then digits, ended by NUL or space) */
static bool octal(const uint8_t *p, size_t n, uint64_t *out)
{
    size_t i = 0;
    uint64_t v = 0;
    size_t digits = 0;

    while (i < n && p[i] == ' ')
    {
        i++;
    }

    for (; i < n && p[i] >= '0' && p[i] <= '7'; i++)
    {
        v = (v << 3) | (uint64_t)(p[i] - '0');
        digits++;

        if (v > 0xFFFFFFFFull)
        {
            return false;
        }
    }

    for (; i < n; i++)
    {
        if (p[i] != '\0' && p[i] != ' ')
        {
            return false;
        }
    }

    *out = v;
    return digits > 0;
}

static bool magic_ok(const uint8_t *h)
{
    return (memcmp(h + 257, "ustar\0" "00", 8) == 0) ||
           (memcmp(h + 257, "ustar  \0", 8) == 0);
}

static bool checksum_ok(const uint8_t *h)
{
    uint64_t want;
    uint32_t sum = 0;

    if (!octal(h + 148, 8, &want))
    {
        return false;
    }

    for (size_t i = 0; i < BLOCK; i++)
    {
        sum += (i >= 148 && i < 156) ? (uint32_t)' ' : h[i];
    }

    return sum == want;
}

/* "a.be" to 31 characters of a-z 0-9 _ . - , not starting with '.' */
static bool be_name_ok(const char *name)
{
    size_t n = strlen(name);

    if (n < 4 || n >= ADDON_WCA_NAME_LEN || name[0] == '.' ||
        strcmp(name + n - 3, ".be") != 0 || strstr(name, "..") != NULL)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        char c = name[i];

        if (!((c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_' ||
              c == '.' || c == '-'))
        {
            return false;
        }
    }

    return true;
}

/* the name for a sentence: 31 characters, printable ASCII only */
static void show_name(const uint8_t *raw, char *out)
{
    size_t i = 0;

    for (; i < ADDON_WCA_NAME_LEN - 1 && i < 100 && raw[i] != '\0'; i++)
    {
        out[i] = (raw[i] >= 0x20 && raw[i] < 0x7f) ? (char)raw[i] : '?';
    }

    out[i] = '\0';
}

/* the current header into w->name / w->remain: NULL, or the refusal */
static const char *take_header(addon_wca_t *w)
{
    const uint8_t *h = w->hdr;
    char shown[ADDON_WCA_NAME_LEN];
    uint64_t size;

    if (!magic_ok(h) || !checksum_ok(h) || !octal(h + 124, 12, &size))
    {
        return fail(w, ADDON_WCA_E_ARCHIVE, NULL);
    }

    if (h[156] != '0' && h[156] != '\0')
    {
        return fail(w, ADDON_WCA_E_NOT_PLAIN, NULL);
    }

    if (h[345] != '\0')
    {
        return fail(w, ADDON_WCA_E_NOT_TOP, NULL);
    }

    const uint8_t *name = h;
    size_t n = strnlen((const char *)h, 100);

    if (n >= 2 && name[0] == '.' && name[1] == '/')
    {
        name += 2;
        n -= 2;
    }

    for (size_t i = 0; i < n; i++)
    {
        if (name[i] == '/')
        {
            return fail(w, ADDON_WCA_E_NOT_TOP, NULL);
        }
    }

    show_name(name, shown);
    memcpy(w->name, shown, sizeof(w->name));

    bool manifest = (n == sizeof(ADDON_WCA_MANIFEST) - 1) &&
                    memcmp(name, ADDON_WCA_MANIFEST, n) == 0;
    bool ui = (n == sizeof(ADDON_UI_FILE) - 1) &&
              memcmp(name, ADDON_UI_FILE, n) == 0;
    bool be = be_name_ok(w->name) && strlen(w->name) == n;

    /* a name over 31 characters was cut by show_name: never a .be then */
    if (!manifest && !ui && !be)
    {
        return fail(w, ADDON_WCA_E_NAME, shown);
    }

    if (w->n_files == 0 && !manifest)
    {
        return fail(w, ADDON_WCA_E_FIRST, NULL);
    }

    for (size_t i = 0; i < w->n_files; i++)
    {
        if (strcmp(w->seen[i], w->name) == 0)
        {
            return fail(w, ADDON_WCA_E_DUPLICATE, shown);
        }
    }

    if (w->n_files >= ADDON_WCA_FILES_MAX)
    {
        return fail(w, ADDON_WCA_E_TOO_MANY, NULL);
    }

    if ((manifest && size > ADDON_MANIFEST_MAX) ||
        (ui && size > w->ui_max) ||
        (be && size + w->src_total > ADDON_SRC_MAX))
    {
        return fail(w, manifest ? ADDON_WCA_E_MANIFEST_BIG
                                : ui ? ADDON_WCA_E_UI_BIG
                                     : ADDON_WCA_E_SRC_BIG, NULL);
    }

    memcpy(w->seen[w->n_files++], w->name, sizeof(w->name));
    w->is_manifest = manifest;
    w->src_total += be ? (uint32_t)size : 0;
    w->remain = (size_t)size;
    w->pad = (BLOCK - (size_t)(size % BLOCK)) % BLOCK;
    return NULL;
}

/* ---- the stream -------------------------------------------------------- */

static const char *call_end(addon_wca_t *w, const addon_wca_ops_t *ops,
                            void *ctx)
{
    const char *r = NULL;

    if (w->is_manifest)
    {
        w->manifest[w->mlen] = '\0';
        w->manifest_done = true;
    }

    if (ops != NULL && ops->file_end != NULL)
    {
        r = ops->file_end(ctx, w->name);
    }

    w->state = (w->pad > 0) ? ADDON_WCA_PAD : ADDON_WCA_HEADER;
    return r;
}

/* a whole header block has arrived */
static const char *on_header(addon_wca_t *w, const addon_wca_ops_t *ops,
                             void *ctx)
{
    const char *r;

    if (all_zero(w->hdr, BLOCK))
    {
        if (++w->zero_blocks == 2)
        {
            w->state = ADDON_WCA_TRAILER;
        }

        return NULL;
    }

    if (w->zero_blocks != 0)
    {
        return fail(w, ADDON_WCA_E_ARCHIVE, NULL);  /* data after one zero */
    }

    r = take_header(w);

    if (r != NULL)
    {
        return r;
    }

    if (ops != NULL && ops->file_begin != NULL)
    {
        r = ops->file_begin(ctx, w->name, w->remain);

        if (r != NULL)
        {
            return r;
        }
    }

    if (w->remain > 0)
    {
        w->state = ADDON_WCA_DATA;
        return NULL;
    }

    return call_end(w, ops, ctx);
}

static const char *on_data(addon_wca_t *w, const uint8_t *d, size_t n,
                           const addon_wca_ops_t *ops, void *ctx)
{
    if (w->is_manifest)
    {
        memcpy(w->manifest + w->mlen, d, n);
        w->mlen += n;
    }

    if (ops != NULL && ops->file_data != NULL)
    {
        const char *r = ops->file_data(ctx, d, n);

        if (r != NULL)
        {
            return r;
        }
    }

    w->remain -= n;
    return (w->remain == 0) ? call_end(w, ops, ctx) : NULL;
}

static size_t min_size(size_t a, size_t b)
{
    return (a < b) ? a : b;
}

const char *addon_wca_feed(addon_wca_t *w, const uint8_t *data, size_t len,
                           const addon_wca_ops_t *ops, void *ctx)
{
    while (len > 0 && w->failed == NULL)
    {
        size_t n;
        const char *r = NULL;

        switch (w->state)
        {
        case ADDON_WCA_HEADER:
            n = min_size(BLOCK - w->hdr_fill, len);
            memcpy(w->hdr + w->hdr_fill, data, n);
            w->hdr_fill = (uint16_t)(w->hdr_fill + n);

            if (w->hdr_fill == BLOCK)
            {
                w->hdr_fill = 0;
                r = on_header(w, ops, ctx);
            }

            break;
        case ADDON_WCA_DATA:
            n = min_size(w->remain, len);
            r = on_data(w, data, n, ops, ctx);
            break;
        case ADDON_WCA_PAD:
            n = min_size(w->pad, len);
            w->pad -= n;

            if (w->pad == 0)
            {
                w->state = ADDON_WCA_HEADER;
            }

            break;
        default:                        /* the trailer: zeros to the end  */
            n = len;

            if (!all_zero(data, n))
            {
                r = fail(w, ADDON_WCA_E_ARCHIVE, NULL);
            }

            break;
        }

        data += n;
        len -= n;

        if (r != NULL && w->failed == NULL)
        {
            w->failed = r;              /* the glue's own sentence         */
        }
    }

    return w->failed;
}

const char *addon_wca_finish(addon_wca_t *w)
{
    if (w->failed != NULL)
    {
        return w->failed;
    }

    if (w->state == ADDON_WCA_DATA || w->state == ADDON_WCA_PAD ||
        w->hdr_fill > 0)
    {
        return fail(w, ADDON_WCA_E_TRUNCATED, NULL);
    }

    if (w->zero_blocks == 1)
    {
        return fail(w, ADDON_WCA_E_ARCHIVE, NULL);
    }

    if (!w->manifest_done)
    {
        return fail(w, ADDON_WCA_E_FIRST, NULL);
    }

    return NULL;
}

const char *addon_wca_main_check(addon_wca_t *w, const char *main)
{
    for (size_t i = 0; i < w->n_files; i++)
    {
        if (strcmp(w->seen[i], main) == 0)
        {
            return NULL;
        }
    }

    return fail(w, ADDON_WCA_E_NO_MAIN, main);
}

/* ---- the firmware check ------------------------------------------------ */

/* X.Y.Z of @p s (whole numbers) into v[3]; @p whole: nothing may follow
   (else it may, a "-beta.1924"). */
static bool triple(const char *s, uint32_t v[3], bool whole)
{
    for (int k = 0; k < 3; k++)
    {
        size_t digits = 0;

        v[k] = 0;

        while (s[digits] >= '0' && s[digits] <= '9' && digits < 6)
        {
            v[k] = v[k] * 10 + (uint32_t)(s[digits] - '0');
            digits++;
        }

        if (digits == 0 || (s[digits] >= '0' && s[digits] <= '9'))
        {
            return false;
        }

        s += digits;

        if (k < 2)
        {
            if (*s != '.')
            {
                return false;
            }

            s++;
        }
    }

    return !whole || *s == '\0';
}

addon_wca_err_t addon_wca_firmware_ok(const char *want, const char *running)
{
    uint32_t need[3];
    uint32_t have[3] = { 0, 0, 0 };

    if (want == NULL || want[0] == '\0')
    {
        return ADDON_WCA_OK;
    }

    if (strncmp(want, ">=", 2) != 0 || !triple(want + 2, need, true))
    {
        return ADDON_WCA_E_FW_FORM;
    }

    if (running == NULL || !triple(running, have, false))
    {
        have[0] = have[1] = have[2] = 0;
    }

    for (int k = 0; k < 3; k++)
    {
        if (have[k] != need[k])
        {
            return (have[k] > need[k]) ? ADDON_WCA_OK : ADDON_WCA_E_FW_NEEDS;
        }
    }

    return ADDON_WCA_OK;
}

/* ---- the install route's pure parts ------------------------------------ */

bool addon_wca_is_package_name(const char *name)
{
    size_t n = strlen(name);

    return strcmp(name, ADDON_WCA_MANIFEST) == 0 ||
           strcmp(name, ADDON_UI_FILE) == 0 ||
           (n >= 3 && strcmp(name + n - 3, ".be") == 0);
}

size_t addon_wca_audit(char *buf, size_t cap, const char *id,
                       const char *version, bool upgrade)
{
    int w = snprintf(buf, cap, "%s %s %s", id,
                     upgrade ? "upgraded" : "installed", version);

    if (w < 0 || cap == 0)
    {
        return 0;
    }

    return ((size_t)w < cap) ? (size_t)w : cap - 1;
}

/* @p s into @p out as JSON string content (control characters become ?) */
static size_t put_esc(char *out, size_t cap, size_t at, const char *s)
{
    for (; *s != '\0' && at + 3 < cap; s++)
    {
        if (*s == '"' || *s == '\\')
        {
            out[at++] = '\\';
            out[at++] = *s;
        }
        else
        {
            out[at++] = ((unsigned char)*s < 0x20) ? '?' : *s;
        }
    }

    out[at] = '\0';
    return at;
}

/* @p lit into @p buf at @p *at; false when it did not fit */
static bool put_lit(char *buf, size_t cap, size_t *at, const char *lit)
{
    int w = snprintf(buf + *at, cap - *at, "%s", lit);

    if (w < 0 || (size_t)w >= cap - *at)
    {
        return false;
    }

    *at += (size_t)w;
    return true;
}

/* @p s escaped, then @p tail */
static bool put_str(char *buf, size_t cap, size_t *at, const char *s,
                    const char *tail)
{
    if (strlen(s) * 2 + strlen(tail) + 2 >= cap - *at)
    {
        return false;                   /* the worst case would not fit */
    }

    *at = put_esc(buf, cap, *at, s);
    return put_lit(buf, cap, at, tail);
}

addon_recover_t addon_recover_action(bool dir_exists, bool dir_manifest,
                                     bool old_manifest)
{
    if (!old_manifest)
    {
        return ADDON_RECOVER_DISCARD;
    }

    if (!dir_exists)
    {
        return ADDON_RECOVER_RESTORE;
    }

    return dir_manifest ? ADDON_RECOVER_DISCARD : ADDON_RECOVER_REPLACE;
}

size_t addon_wca_answer(char *buf, size_t cap, const char *id,
                        const char *version, const char *name,
                        const char *from, bool upgrade, bool kept)
{
    size_t at = 0;
    char head[48];

    snprintf(head, sizeof(head), "{\"installed\":\"%s\",\"version\":\"", id);
    buf[0] = '\0';

    if (cap == 0 || !put_lit(buf, cap, &at, head) ||
        !put_str(buf, cap, &at, version, "\",\"name\":\"") ||
        !put_str(buf, cap, &at, name, "\",\"upgrade\":") ||
        !put_lit(buf, cap, &at, upgrade ? "true" : "false") ||
        !put_lit(buf, cap, &at, ",\"from\":\"") ||
        !put_str(buf, cap, &at, from, "\",\"settings\":\"") ||
        !put_lit(buf, cap, &at, kept ? "kept" : "new") ||
        !put_lit(buf, cap, &at, "\",\"restart_needed\":true}"))
    {
        return 0;
    }

    return at;
}
