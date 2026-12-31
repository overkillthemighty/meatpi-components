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
 * @file addon_update_list.c
 * @brief PURE (2026-12-30, host-tested): the bounded parse of the add-on
 *        release list (schema 1) with every field rule, and the selection of
 *        the release an installed add-on is offered. See addon_update_core.h.
 */
#include "addon_update_core.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "cJSON.h"

/* ---- small readers ------------------------------------------------------------- */

static const char *get_str(const cJSON *o, const char *key)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);

    return (cJSON_IsString(v) && v->valuestring != NULL) ? v->valuestring : NULL;
}

/** A whole number in [lo, hi] at @p key; false when missing or out of range. */
static bool get_whole(const cJSON *o, const char *key, double lo, double hi,
                      double *out)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);

    if (!cJSON_IsNumber(v) || v->valuedouble < lo || v->valuedouble > hi ||
        (double)(int64_t)v->valuedouble != v->valuedouble)
    {
        return false;
    }

    *out = v->valuedouble;
    return true;
}

/** Copy a text for people: control characters become spaces, a cut is
 *  made between characters (UTF-8). */
static void copy_text(char *dst, size_t cap, const char *src)
{
    size_t len = strlen(src);

    if (len > cap - 1U)
    {
        len = cap - 1U;

        while (len > 0 && ((unsigned char)src[len] & 0xC0U) == 0x80U)
        {
            len--;
        }
    }

    for (size_t i = 0; i < len; i++)
    {
        unsigned char c = (unsigned char)src[i];

        dst[i] = (c < 0x20U || c == 0x7FU) ? ' ' : (char)c;
    }

    dst[len] = '\0';
}

bool adu_id_valid(const char *id)
{
    size_t n = strlen(id);

    if (n < 1U || n > 15U)
    {
        return false;
    }

    for (size_t i = 0; i < n; i++)
    {
        if (!(islower((unsigned char)id[i]) || isdigit((unsigned char)id[i]) ||
              id[i] == '_'))
        {
            return false;
        }
    }

    return true;
}

static bool sha_ok(const char *s)
{
    if (strlen(s) != 64U)
    {
        return false;
    }

    for (size_t i = 0; i < 64U; i++)
    {
        if (!(isdigit((unsigned char)s[i]) || (s[i] >= 'a' && s[i] <= 'f')))
        {
            return false;
        }
    }

    return true;
}

/** "YYYY-MM-DD" shaped. */
static bool date_ok(const char *s)
{
    if (strlen(s) != 10U)
    {
        return false;
    }

    for (size_t i = 0; i < 10U; i++)
    {
        bool dash = i == 4U || i == 7U;

        if (dash ? (s[i] != '-') : !isdigit((unsigned char)s[i]))
        {
            return false;
        }
    }

    return true;
}

/** A notes path or address: printable ASCII without space, quote or backslash. */
static bool notes_ok(const char *s)
{
    for (; *s != '\0'; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (c <= 0x20U || c >= 0x7FU || c == '"' || c == '\\')
        {
            return false;
        }
    }

    return true;
}

/* ---- one release ------------------------------------------------------------------- */

static bool parse_perms(const cJSON *r, adu_release_t *out)
{
    const cJSON *arr = cJSON_GetObjectItemCaseSensitive(r, "permissions");
    const char *names[ADU_MAX_PERMS];
    size_t n = 0;
    char why[64];

    if (arr != NULL && !cJSON_IsNull(arr))
    {
        const cJSON *p;

        if (!cJSON_IsArray(arr))
        {
            return false;
        }

        cJSON_ArrayForEach(p, arr)
        {
            if (n >= ADU_MAX_PERMS || !cJSON_IsString(p) || p->valuestring == NULL)
            {
                return false;
            }

            names[n++] = p->valuestring;
        }
    }

    /* an unknown or over-long name refuses the whole list: the release is
       dropped and the add-on shows as needing a newer firmware (fail closed) */
    return addon_manager_perms_parse(names, n, &out->perms, why, sizeof(why)) == ESP_OK;
}

static void parse_resources(const cJSON *r, adu_release_t *out)
{
    const cJSON *res = cJSON_GetObjectItemCaseSensitive(r, "resources");
    double v;

    if (!cJSON_IsObject(res))
    {
        return;
    }

    if (get_whole(res, "psram_kb", 0, 65535.0, &v))
    {
        out->psram_kb = (uint16_t)v;
    }

    if (get_whole(res, "sd_kb", 0, 2147483647.0, &v))
    {
        out->sd_kb = (uint32_t)v;
    }

    const char *cpu = get_str(res, "cpu");

    if (cpu != NULL && (strcmp(cpu, "low") == 0 || strcmp(cpu, "normal") == 0))
    {
        snprintf(out->cpu, sizeof(out->cpu), "%s", cpu);
    }
}

/** False: the release is malformed and is dropped. */
static bool parse_release(const cJSON *r, adu_release_t *out)
{
    const char *s;
    const cJSON *v;
    double d;

    memset(out, 0, sizeof(*out));

    if (!cJSON_IsObject(r))
    {
        return false;
    }

    s = get_str(r, "version");

    if (s == NULL || strlen(s) >= ADU_VER_LEN || !adu_version_parse(s, &out->ver))
    {
        return false;
    }

    snprintf(out->version, sizeof(out->version), "%s", s);

    int ch = adu_channel_from_str(get_str(r, "channel"));

    if (ch < 0)
    {
        return false;
    }

    out->channel = (uint8_t)ch;

    v = cJSON_GetObjectItemCaseSensitive(r, "min_fw");

    if (v != NULL && !cJSON_IsNull(v))
    {
        adu_version_t mv;

        s = cJSON_IsString(v) ? v->valuestring : NULL;

        if (s == NULL || strlen(s) >= ADU_MINFW_LEN ||
            (s[0] != '\0' && !adu_version_parse(s, &mv)))
        {
            return false;
        }

        snprintf(out->min_fw, sizeof(out->min_fw), "%s", s);
    }

    v = cJSON_GetObjectItemCaseSensitive(r, "yanked");

    if (v != NULL && !cJSON_IsNull(v))
    {
        if (!cJSON_IsBool(v))
        {
            return false;   /* a yank that is not understood is not ignored */
        }

        out->yanked = cJSON_IsTrue(v);
    }

    const cJSON *pkg = cJSON_GetObjectItemCaseSensitive(r, "package");

    if (!cJSON_IsObject(pkg))
    {
        return false;
    }

    s = get_str(pkg, "url");

    if (s == NULL || strlen(s) >= ADU_URL_LEN || !adu_url_is_https(s) ||
        !notes_ok(s))
    {
        return false;
    }

    snprintf(out->url, sizeof(out->url), "%s", s);

    if (!get_whole(pkg, "size", 1.0, (double)addon_manager_package_max(), &d))
    {
        return false;
    }

    out->size = (uint32_t)d;
    s = get_str(pkg, "sha256");

    if (s == NULL || !sha_ok(s))
    {
        return false;
    }

    snprintf(out->sha256, sizeof(out->sha256), "%s", s);

    if (!parse_perms(r, out))
    {
        return false;
    }

    /* the rest is for people: a bad value is left out, the release stays */
    s = get_str(r, "date");

    if (s != NULL && date_ok(s))
    {
        snprintf(out->date, sizeof(out->date), "%s", s);
    }

    s = get_str(r, "summary");

    if (s != NULL)
    {
        copy_text(out->summary, sizeof(out->summary), s);
    }

    s = get_str(r, "notes");

    if (s != NULL && strlen(s) < ADU_NOTES_LEN && notes_ok(s))
    {
        snprintf(out->notes, sizeof(out->notes), "%s", s);
    }

    s = get_str(r, "yank_reason");

    if (s != NULL)
    {
        copy_text(out->yank_reason, sizeof(out->yank_reason), s);
    }

    parse_resources(r, out);
    return true;
}

/* ---- the list ---------------------------------------------------------------------- */

const char *adu_parse_code(adu_parse_rc_t rc)
{
    switch (rc)
    {
        case ADU_PARSE_INVALID:      return "list_invalid";
        case ADU_PARSE_WRONG_DEVICE: return "list_wrong_device";
        case ADU_PARSE_TOO_LARGE:    return "too_large";
        default:                     return "";
    }
}

const adu_addon_t *adu_list_find(const adu_list_t *l, const char *id)
{
    for (size_t i = 0; l != NULL && id != NULL && i < l->n_addons; i++)
    {
        if (strcmp(l->addon[i].id, id) == 0)
        {
            return &l->addon[i];
        }
    }

    return NULL;
}

const adu_release_t *adu_list_release(const adu_list_t *l, const adu_addon_t *a,
                                      size_t i)
{
    return (l != NULL && a != NULL && i < a->n) ? &l->rel[a->first + i] : NULL;
}

/** Newest first, in place; equal versions cannot occur (a repeat is dropped). */
static void sort_newest_first(adu_release_t *r, size_t n)
{
    for (size_t i = 1; i < n; i++)
    {
        adu_release_t key = r[i];
        size_t j = i;

        while (j > 0 && adu_version_cmp(&r[j - 1].ver, &key.ver) < 0)
        {
            r[j] = r[j - 1];
            j--;
        }

        r[j] = key;
    }
}

/** The releases of one add-on into the pool. */
static void parse_releases(const cJSON *releases, adu_list_t *out,
                           adu_addon_t *a)
{
    const cJSON *r;

    a->first = out->n_rel;
    a->n = 0;

    if (!cJSON_IsArray(releases))
    {
        return;
    }

    cJSON_ArrayForEach(r, releases)
    {
        adu_release_t *slot = &out->rel[out->n_rel];
        bool dup = false;

        if (a->n >= ADU_MAX_PER_ADDON || out->n_rel >= ADU_POOL_MAX)
        {
            out->dropped++;     /* over a bound */
            continue;
        }

        if (!parse_release(r, slot))
        {
            out->dropped++;
            continue;
        }

        for (size_t i = 0; i < a->n; i++)
        {
            dup = dup || adu_version_cmp(&out->rel[a->first + i].ver, &slot->ver) == 0;
        }

        if (dup)
        {
            out->dropped++;     /* a version listed twice: the first wins */
            continue;
        }

        out->n_rel++;
        a->n++;
    }

    sort_newest_first(&out->rel[a->first], a->n);
}

static void parse_addon(const cJSON *item, adu_list_t *out)
{
    const char *id = cJSON_IsObject(item) ? get_str(item, "id") : NULL;

    if (id == NULL || !adu_id_valid(id) || adu_list_find(out, id) != NULL ||
        out->n_addons >= ADU_MAX_ADDONS)
    {
        out->skipped_addons++;      /* a bad or repeated id (the first wins) */
        return;
    }

    adu_addon_t *a = &out->addon[out->n_addons];
    const char *s;

    memset(a, 0, sizeof(*a));
    snprintf(a->id, sizeof(a->id), "%s", id);
    s = get_str(item, "name");
    copy_text(a->name, sizeof(a->name), (s != NULL && s[0] != '\0') ? s : id);
    s = get_str(item, "summary");

    if (s != NULL)
    {
        copy_text(a->summary, sizeof(a->summary), s);
    }

    s = get_str(item, "homepage");

    if (s != NULL && adu_url_is_https(s) && strlen(s) < ADU_HOMEPAGE_LEN &&
        notes_ok(s))
    {
        snprintf(a->homepage, sizeof(a->homepage), "%s", s);
    }

    parse_releases(cJSON_GetObjectItemCaseSensitive(item, "releases"), out, a);
    out->n_addons++;
}

static adu_parse_rc_t parse_root(const cJSON *root, const char *device_type,
                                 adu_list_t *out, char *err, size_t err_len)
{
    const cJSON *v;
    const char *s;

    if (!cJSON_IsObject(root))
    {
        snprintf(err, err_len, "not a JSON object");
        return ADU_PARSE_INVALID;
    }

    v = cJSON_GetObjectItemCaseSensitive(root, "schema");

    if (!cJSON_IsNumber(v) || v->valuedouble != 1.0)
    {
        snprintf(err, err_len, "schema is not 1");
        return ADU_PARSE_INVALID;
    }

    s = get_str(root, "kind");

    if (s == NULL || strcmp(s, "addons") != 0)
    {
        snprintf(err, err_len, "kind is not addons");
        return ADU_PARSE_INVALID;
    }

    s = get_str(root, "device_type");

    if (s == NULL)
    {
        snprintf(err, err_len, "no device_type");
        return ADU_PARSE_INVALID;
    }

    if (device_type == NULL || strcmp(s, device_type) != 0)
    {
        snprintf(err, err_len, "the list is for %s", s);
        return ADU_PARSE_WRONG_DEVICE;
    }

    snprintf(out->device_type, sizeof(out->device_type), "%s", s);
    s = get_str(root, "updated");

    if (s != NULL)
    {
        copy_text(out->updated, sizeof(out->updated), s);
    }

    const cJSON *addons = cJSON_GetObjectItemCaseSensitive(root, "addons");

    if (!cJSON_IsArray(addons))
    {
        snprintf(err, err_len, "no addons array");
        return ADU_PARSE_INVALID;
    }

    cJSON_ArrayForEach(v, addons)
    {
        parse_addon(v, out);
    }

    return ADU_PARSE_OK;
}

adu_parse_rc_t adu_list_parse(const char *json, size_t len,
                              const char *device_type, adu_list_t *out,
                              char *err, size_t err_len)
{
    char why[48] = "";
    adu_parse_rc_t rc;
    cJSON *root;

    memset(out, 0, sizeof(*out));

    if (json == NULL || len == 0)
    {
        rc = ADU_PARSE_INVALID;
        snprintf(why, sizeof(why), "empty");
    }
    else if (len > ADU_LIST_MAX_BYTES)
    {
        rc = ADU_PARSE_TOO_LARGE;
        snprintf(why, sizeof(why), "over 48 KB");
    }
    else
    {
        root = cJSON_ParseWithLength(json, len);
        rc = parse_root(root, device_type, out, why, sizeof(why));
        cJSON_Delete(root);
    }

    if (rc != ADU_PARSE_OK)
    {
        memset(out, 0, sizeof(*out));   /* nothing half read is left */
    }

    if (err != NULL && err_len > 0)
    {
        snprintf(err, err_len, "%s", why);
    }

    return rc;
}

/* ---- the selection ------------------------------------------------------------------ */

static void set_reason(adu_selection_t *s, const char *r)
{
    snprintf(s->reason, sizeof(s->reason), "%s", r);
}

void adu_select(const adu_list_t *l, const char *id, const char *installed,
                uint8_t channel, const char *running, adu_fw_ok_fn fw_ok,
                adu_selection_t *out)
{
    const adu_addon_t *a = adu_list_find(l, id);
    adu_version_t have;
    bool have_ok;

    memset(out, 0, sizeof(*out));

    if (a == NULL)
    {
        set_reason(out, "not_listed");
        return;
    }

    out->listed = true;
    have_ok = installed != NULL && adu_version_parse(installed, &have);

    /* is the installed version in the list, and withdrawn? (any channel) */
    for (size_t i = 0; i < a->n; i++)
    {
        const adu_release_t *r = adu_list_release(l, a, i);
        bool same = have_ok ? adu_version_cmp(&r->ver, &have) == 0
                            : (installed != NULL && strcmp(r->version, installed) == 0);

        if (same)
        {
            out->known = true;
            out->installed_yanked = r->yanked;
            snprintf(out->yank_reason, sizeof(out->yank_reason), "%s",
                     r->yank_reason);
            break;
        }
    }

    /* the candidates are newest first: the first that fits is the newest */
    for (size_t i = 0; i < a->n; i++)
    {
        const adu_release_t *r = adu_list_release(l, a, i);

        if (r->yanked || !adu_channel_visible(channel, r->channel))
        {
            continue;
        }

        if (have_ok && adu_version_cmp(&r->ver, &have) <= 0)
        {
            break;      /* nothing newer is left: no downgrade is offered */
        }

        if (fw_ok == NULL || fw_ok(r->min_fw, running))
        {
            out->offer = r;
            break;
        }

        if (out->blocked == NULL)
        {
            out->blocked = r;
        }
    }

    if (out->offer != NULL)
    {
        out->available = true;
        set_reason(out, have_ok ? "" : "unknown_version");
    }
    else if (out->blocked != NULL)
    {
        set_reason(out, "needs_firmware");
        snprintf(out->needs_fw, sizeof(out->needs_fw), "%s", out->blocked->min_fw);
    }
    else
    {
        set_reason(out, have_ok ? "up_to_date" : "unknown_version");
    }
}
