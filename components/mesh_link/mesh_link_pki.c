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
 * @file mesh_link_pki.c
 * @brief PKI-only sends and their refusals (pure, 2026-12-10).
 */
#include "mesh_link_pki.h"

#include <stdio.h>

bool ml_pki_is_refusal(uint32_t e)
{
    return e == ML_ROUTING_PKI_FAILED || e == ML_ROUTING_PKI_UNKNOWN_PUBKEY ||
           e == ML_ROUTING_PKI_SEND_FAIL_PUBKEY;
}

bool ml_pki_for(const ml_auth_cfg_t *cfg, uint32_t to, const uint8_t **pubkey)
{
    *pubkey = NULL;
    if (!cfg->require_pki || to == ML_NODE_BCAST)
    {
        return false;
    }
    for (int i = 0; i < cfg->n_allow; i++)
    {
        if (cfg->allow[i].node == to && cfg->allow[i].key_set)
        {
            *pubkey = cfg->allow[i].key;
            break;
        }
    }
    return true;
}

bool ml_pki_key_refused(bool require_pki, const char *name, const char *key,
                        char *err, size_t err_len)
{
    if (!require_pki || (key != NULL && key[0] != '\0'))
    {
        return false;
    }
    /* worst case (15-char name) must fit SM_ERR_LEN (128) whole */
    snprintf(err, err_len, "allow \"%s\": key required while require_pki is on "
             "(Security > Public Key in Meshtastic)", name);
    return true;
}

void ml_sent_note(ml_sent_t *s, uint32_t id, uint32_t to, int64_t at_us)
{
    s->to[s->next] = to;
    s->at_us[s->next] = at_us;
    s->id[s->next] = id;
    s->next = (uint8_t)((s->next + 1) % ML_SENT_MAX);
}

void ml_sent_drop(ml_sent_t *s, uint32_t id)
{
    for (int i = 0; i < ML_SENT_MAX; i++)
    {
        if (id != 0 && s->id[i] == id)
        {
            s->id[i] = 0;
        }
    }
}

bool ml_sent_find(const ml_sent_t *s, uint32_t id, uint32_t *to,
                  int64_t *at_us)
{
    if (id == 0)
    {
        return false;
    }
    for (int i = 0; i < ML_SENT_MAX; i++)
    {
        if (s->id[i] == id)
        {
            *to = s->to[i];
            if (at_us != NULL)
            {
                *at_us = s->at_us[i];
            }
            return true;
        }
    }
    return false;
}

bool ml_pki_refusal_accept(const ml_sent_t *s, uint32_t my_node, uint32_t from,
                           uint32_t request_id, uint32_t error,
                           uint32_t transport, int64_t now_us, uint32_t *to)
{
    int64_t at = 0;
    uint32_t dest = 0;

    if (!ml_pki_is_refusal(error) || my_node == 0 || from != my_node ||
        transport != 0 || !ml_sent_find(s, request_id, &dest, &at) ||
        now_us < at || now_us - at > ML_REFUSAL_WINDOW_US)
    {
        return false;
    }
    if (to != NULL)
    {
        *to = dest;
    }
    return true;
}

bool ml_pki_warn_due(ml_pki_warn_t *w, int64_t now_us, uint32_t *skipped)
{
    if (w->at_us != 0 && now_us - w->at_us < ML_PKI_WARN_US)
    {
        w->suppressed++;
        return false;
    }
    if (skipped != NULL)
    {
        *skipped = w->suppressed;
    }
    w->at_us = (now_us != 0) ? now_us : 1;
    w->suppressed = 0;
    return true;
}
