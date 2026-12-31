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
 * @file addon_wca_check.c
 * @brief PURE: what an install checks in a package's manifest once it is
 *        read: the `firmware` field against the running version (moved here
 *        from addon_wca_core.c, 2026-12-30, which also takes a pre-release
 *        now) and the id, version and permissions a release list names
 *        (addon_manager_install_buffer, 2026-12-30). Host-tested.
 */
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

/* ---- the firmware check ------------------------------------------------ */

#define ADDON_FW_FIELD_MAX 48

typedef struct
{
    uint32_t num[3];
    uint8_t  pre;           /* 0 a release, 1 alfa, 2 beta (fw_update's order) */
    uint32_t pre_n;
} fw_ver_t;

/* a whole number of 1 to 6 digits at *s; *s moves past it */
static bool number(const char **s, uint32_t *v)
{
    size_t digits = 0;

    *v = 0;

    while ((*s)[digits] >= '0' && (*s)[digits] <= '9' && digits < 6)
    {
        *v = *v * 10 + (uint32_t)((*s)[digits] - '0');
        digits++;
    }

    if (digits == 0 || ((*s)[digits] >= '0' && (*s)[digits] <= '9'))
    {
        return false;
    }

    *s += digits;
    return true;
}

/* X.Y.Z[-alfa.N|-beta.N] of @p s. @p whole: nothing may follow (a manifest's
   text); else a tail is ignored (the running version's "-3-gabc-dirty"). */
static bool parse_ver(const char *s, bool whole, fw_ver_t *v)
{
    memset(v, 0, sizeof(*v));

    for (int k = 0; k < 3; k++)
    {
        if (!number(&s, &v->num[k]))
        {
            return false;
        }

        if (k < 2)
        {
            if (*s != '.')
            {
                return false;
            }

            s++;
        }
    }

    if ((strncmp(s, "-alfa.", 6) == 0 || strncmp(s, "-beta.", 6) == 0))
    {
        uint8_t pre = (s[1] == 'a') ? 1 : 2;
        const char *n = s + 6;
        uint32_t pre_n;

        if (number(&n, &pre_n))
        {
            v->pre = pre;
            v->pre_n = pre_n;
            s = n;
        }
        else if (whole)
        {
            return false;
        }
    }

    return !whole || *s == '\0';
}

addon_wca_err_t addon_wca_firmware_ok(const char *want, const char *running)
{
    fw_ver_t need;
    fw_ver_t have;

    if (want == NULL || want[0] == '\0')
    {
        return ADDON_WCA_OK;
    }

    if (strncmp(want, ">=", 2) != 0 || !parse_ver(want + 2, true, &need))
    {
        return ADDON_WCA_E_FW_FORM;
    }

    if (running == NULL || !parse_ver(running, false, &have))
    {
        memset(&have, 0, sizeof(have));
    }

    for (int k = 0; k < 3; k++)
    {
        if (have.num[k] != need.num[k])
        {
            return (have.num[k] > need.num[k]) ? ADDON_WCA_OK
                                               : ADDON_WCA_E_FW_NEEDS;
        }
    }

    /* 2026-12-30: ">=X.Y.Z" alone keeps its old meaning (any build of X.Y.Z
       will do, a beta of it too); a named pre-release is compared in
       fw_update's order: below its release, alfa below beta, N by number */
    if (need.pre == 0)
    {
        return ADDON_WCA_OK;
    }

    if ((have.pre == 0) != (need.pre == 0))
    {
        return (have.pre == 0) ? ADDON_WCA_OK : ADDON_WCA_E_FW_NEEDS;
    }

    if (have.pre != need.pre)
    {
        return (have.pre > need.pre) ? ADDON_WCA_OK : ADDON_WCA_E_FW_NEEDS;
    }

    return (have.pre_n >= need.pre_n) ? ADDON_WCA_OK : ADDON_WCA_E_FW_NEEDS;
}

/* 2026-12-30: the release list's min_fw is a bare version; an install reads
   the same rule from a package's `>=` form, so the device judges both alike */
bool addon_manager_firmware_ok(const char *min_fw, const char *running)
{
    char want[ADDON_FW_FIELD_MAX];

    if (min_fw == NULL || min_fw[0] == '\0')
    {
        return true;        /* a release that names no firmware needs none */
    }

    if (snprintf(want, sizeof(want), ">=%s", min_fw) >= (int)sizeof(want))
    {
        return false;
    }

    return addon_wca_firmware_ok(want, running) == ADDON_WCA_OK;
}

/* ---- the release list's id, version and permissions -------------------- */

const char *addon_wca_want_check(const addon_manifest_t *man,
                                 const addon_install_opts_t *o, char *buf,
                                 size_t cap)
{
    if (o == NULL)
    {
        return NULL;
    }

    bool id_bad = o->want_id != NULL && strcmp(man->id, o->want_id) != 0;
    bool ver_bad = o->want_version != NULL &&
                   strcmp(man->version, o->want_version) != 0;

    if (id_bad || ver_bad)
    {
        /* the list's id and version, as far as it named them */
        snprintf(buf, cap,
                 "the package is %s %s, the release list says %s %s", man->id,
                 man->version,
                 (o->want_id != NULL) ? o->want_id : man->id,
                 (o->want_version != NULL) ? o->want_version : man->version);
        return buf;
    }

    if (o->want_perms != NULL && !addon_perms_same(&man->perms, o->want_perms))
    {
        snprintf(buf, cap, "%s", ADDON_WCA_ERR_PERMS);
        return buf;
    }

    return NULL;
}

/* 2026-12-30: an update checked one version of the add-on and finds another
   in the folder by the time it installs (a manual .wca install, an uninstall
   and a new install): it does not overwrite it */
const char *addon_wca_from_check(const addon_install_opts_t *o, const char *held,
                                 char *buf, size_t cap)
{
    if (o == NULL || o->want_from == NULL || strcmp(o->want_from, held) == 0)
    {
        return NULL;
    }

    snprintf(buf, cap, ADDON_WCA_FMT_CHANGED,
             (o->want_from[0] != '\0') ? o->want_from : "none",
             (held[0] != '\0') ? held : "none");
    return buf;
}
