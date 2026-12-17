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
 * @file ext_manager_table.c
 * @brief PURE: the pack table: sorted, de-duplicated, bounded, and the
 *        phases run over it. Host-tested.
 */
#include "ext_manager_private.h"

#include <string.h>

static bool runs_before(const ext_manager_ext_t *a, const ext_manager_ext_t *b)
{
    if (a->order != b->order)
    {
        return a->order < b->order;
    }

    return strcmp(a->name, b->name) < 0;
}

static bool name_taken(const ext_table_t *t, const char *name)
{
    for (size_t i = 0; i < t->n; i++)
    {
        if (strcmp(t->ext[i]->name, name) == 0)
        {
            return true;
        }
    }

    return false;
}

size_t ext_table_build(ext_table_t *t, const ext_manager_ext_t *const *in,
                       size_t n, ext_skip_fn_t on_skip)
{
    memset(t, 0, sizeof(*t));

    for (size_t i = 0; i < n; i++)
    {
        const ext_manager_ext_t *e = (in != NULL) ? in[i] : NULL;
        ext_skip_t why = EXT_SKIP_NONE;

        if (e == NULL || e->name == NULL || e->name[0] == '\0')
        {
            why = EXT_SKIP_NULL;
        }
        else if (name_taken(t, e->name))
        {
            why = EXT_SKIP_DUPLICATE;
        }
        else if (t->n >= EXT_MANAGER_MAX)
        {
            /* full: the pack that runs last of the 17 is the one left out,
               whatever the link order */
            const ext_manager_ext_t *last = t->ext[t->n - 1];

            if (runs_before(e, last))
            {
                t->n--;

                if (on_skip != NULL)
                {
                    on_skip(last, EXT_SKIP_FULL);
                }
            }
            else
            {
                why = EXT_SKIP_FULL;
            }
        }

        if (why != EXT_SKIP_NONE)
        {
            if (on_skip != NULL)
            {
                on_skip(e, why);
            }

            continue;
        }

        /* insertion: the section's order is the link order, which says
           nothing; the table's is the packs' own */
        size_t at = t->n;

        while (at > 0 && runs_before(e, t->ext[at - 1]))
        {
            t->ext[at] = t->ext[at - 1];
            at--;
        }

        t->ext[at] = e;
        t->n++;
    }

    return t->n;
}

static void hooks_of(const ext_manager_ext_t *e, ext_phase_t ph,
                     esp_err_t (**fn)(void), void (**vfn)(void))
{
    *fn = NULL;
    *vfn = NULL;

    switch (ph)
    {
        case EXT_PHASE_INIT_EARLY: *fn = e->init_early; break;
        case EXT_PHASE_INIT:       *fn = e->init; break;
        case EXT_PHASE_INIT_LATE:  *fn = e->init_late; break;
        case EXT_PHASE_START:      *fn = e->start; break;
        case EXT_PHASE_START_LATE: *fn = e->start_late; break;
        case EXT_PHASE_STOP:       *fn = e->stop; break;
        case EXT_PHASE_ON_SLEEP:   *vfn = e->on_sleep; break;
        case EXT_PHASE_ON_RESTART: *vfn = e->on_restart; break;
        default: break;
    }
}

static esp_err_t call(const ext_manager_ext_t *e, ext_phase_t ph, bool *had)
{
    esp_err_t (*fn)(void);
    void (*vfn)(void);

    hooks_of(e, ph, &fn, &vfn);
    *had = (fn != NULL || vfn != NULL);

    if (fn != NULL)
    {
        return fn();
    }

    if (vfn != NULL)
    {
        vfn();
    }

    return ESP_OK;
}

static bool is_init(ext_phase_t ph)
{
    return ph == EXT_PHASE_INIT_EARLY || ph == EXT_PHASE_INIT ||
           ph == EXT_PHASE_INIT_LATE;
}

esp_err_t ext_table_run(ext_table_t *t, ext_phase_t ph, ext_fail_fn_t on_fail)
{
    esp_err_t first = ESP_OK;

    if (t == NULL || ph >= EXT_PHASE_COUNT)
    {
        return ESP_ERR_INVALID_ARG;
    }

    for (size_t k = 0; k < t->n; k++)
    {
        size_t i = (ph == EXT_PHASE_STOP) ? (t->n - 1 - k) : k;
        bool had = false;

        if (t->failed[i])
        {
            continue;
        }

        esp_err_t err = call(t->ext[i], ph, &had);

        if (!had || err == ESP_OK)
        {
            continue;
        }

        if (is_init(ph))
        {
            t->failed[i] = true;
        }

        if (first == ESP_OK)
        {
            first = err;
        }

        if (on_fail != NULL)
        {
            on_fail(t->ext[i], ph, err);
        }
    }

    return first;
}

bool ext_table_has(const ext_table_t *t, ext_phase_t ph)
{
    for (size_t i = 0; t != NULL && i < t->n; i++)
    {
        esp_err_t (*fn)(void);
        void (*vfn)(void);

        hooks_of(t->ext[i], ph, &fn, &vfn);

        if (fn != NULL || vfn != NULL)
        {
            return true;
        }
    }

    return false;
}

const char *ext_phase_name(ext_phase_t ph)
{
    static const char *const NAMES[EXT_PHASE_COUNT] =
    {
        [EXT_PHASE_INIT_EARLY] = "init_early",
        [EXT_PHASE_INIT]       = "init",
        [EXT_PHASE_INIT_LATE]  = "init_late",
        [EXT_PHASE_START]      = "start",
        [EXT_PHASE_START_LATE] = "start_late",
        [EXT_PHASE_ON_SLEEP]   = "on_sleep",
        [EXT_PHASE_STOP]       = "stop",
        [EXT_PHASE_ON_RESTART] = "on_restart",
    };

    return (ph < EXT_PHASE_COUNT) ? NAMES[ph] : "?";
}
