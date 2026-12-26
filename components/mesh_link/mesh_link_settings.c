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
 * @file mesh_link_settings.c
 * @brief The "mesh_link" settings (standard section 4.1), version 1.
 *
 * `allow` items: {name, node ("!1a2b3c9c" or decimal), key (the sender's
 * public key: base64 as the Meshtastic app shows it, or 64 hex digits;
 * "" = any key only while require_pki is off)}.
 * Off by default and with an empty allow-list: nothing is ever accepted
 * until a sender is named.
 */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"

#include "settings_manager.h"

#include "esp_log.h"

#include "mesh_link_migrate.h"
#include "mesh_link_pki.h"
#include "mesh_link_private.h"

static const settings_field_t ALLOW_ITEMS[] =
{
    SETTINGS_STR_REQ("name", 1, 15, ""),
    SETTINGS_STR_REQ("node", 2, 10, ""),
    SETTINGS_STR_LEN("key", 0, 64, ""),
};

static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL   ("enabled", false),
    SETTINGS_ARRAY  ("allow", ML_ALLOW_MAX, ALLOW_ITEMS, SETTINGS_JSON([])),
    SETTINGS_BOOL   ("require_pki", true),
    SETTINGS_INT    ("window_s", 30, 900, 180),
    SETTINGS_STR_LEN("open_cmds", 0, 63, "S,STATUS,PING"),
    SETTINGS_STR_LEN("commands", 0, 127, ""),
    SETTINGS_BOOL   ("reply_refusals", true),
    /* max 600: the node drops a serial client after 15 min of silence
     * (SerialConsole SERIAL_CONNECTION_TIMEOUT), 2026-12-10 */
    SETTINGS_INT    ("heartbeat_s", 60, 600, 300),
    /* telemetry over the mesh (2026-12-09): `NAME/res[/4]` list, one packet */
    SETTINGS_STR_LEN("report", 0, 600, ""),
    SETTINGS_STR_LEN("report_to", 0, 15, ""),
    /* 2026-12-10: hops for every packet we send (0 = the node's own
     * setting), report ACK + fresh retries, and a slower pace while the
     * car is not active (`report_active` names a value, e.g. a power mode:
     * > 0 and sampled within 5 min = active) */
    SETTINGS_INT    ("hop_limit", 0, 7, 0),
    SETTINGS_INT    ("report_retries", 0, 5, 3),
    SETTINGS_INT    ("report_ack_s", 15, 300, 60),
    SETTINGS_INT    ("report_idle_s", 0, 86400, 0),
    SETTINGS_STR_LEN("report_active", 0, 31, ""),
    /* 2026-12-10: PortNum of a report. 256 is the shared PRIVATE_APP; the
     * private range is 256..511 */
    SETTINGS_INT    ("report_port", 256, 511, 256),
};

static ml_config_t s_cfg EXT_RAM_BSS_ATTR;
static bool s_configured;

const ml_config_t *ml_settings_config(void)
{
    return &s_cfg;
}

bool ml_settings_is_configured(void)
{
    return s_configured;
}

static const char *str_of(const cJSON *o, const char *k)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, k);

    return cJSON_IsString(v) ? v->valuestring : "";
}

/* one allow item -> sender; err names what is wrong */
static esp_err_t parse_sender(const cJSON *item, bool require_pki,
                              ml_sender_t *out, char *err, size_t err_len)
{
    const char *name = str_of(item, "name");
    const char *node = str_of(item, "node");
    const char *key = str_of(item, "key");

    uint32_t scratch;

    memset(out, 0, sizeof(*out));
    snprintf(out->name, sizeof(out->name), "%s", name);
    /* mesh.send's `to` reads "last" and node ids before names */
    if (strcmp(name, "last") == 0 || ml_parse_node(name, &scratch))
    {
        snprintf(err, err_len, "allow: the name \"%s\" is reserved (\"last\" "
                 "or a node id); pick another", name);
        return ESP_ERR_INVALID_ARG;
    }
    if (!ml_parse_node(node, &out->node))
    {
        snprintf(err, err_len, "allow '%s': node \"%s\" is not a node id "
                 "(!1a2b3c9c or 439041180)", name, node);
        return ESP_ERR_INVALID_ARG;
    }
    if (ml_pki_key_refused(require_pki, name, key, err, err_len))
    {
        return ESP_ERR_INVALID_ARG;          /* 2026-12-10 */
    }
    if (key[0] != '\0')
    {
        if (!ml_parse_key(key, out->key))
        {
            snprintf(err, err_len, "allow \"%s\": key not recognised; paste the "
                     "Public Key from Meshtastic (Security > Public Key) or 64 hex",
                     name);
            return ESP_ERR_INVALID_ARG;
        }
        out->key_set = true;
    }
    return ESP_OK;
}

static esp_err_t parse_all(const cJSON *settings, ml_config_t *cfg, char *err,
                           size_t err_len)
{
    const cJSON *allow = cJSON_GetObjectItemCaseSensitive(settings, "allow");
    const cJSON *item = NULL;

    memset(cfg, 0, sizeof(*cfg));
    const cJSON *rp = cJSON_GetObjectItemCaseSensitive(settings, "require_pki");
    cfg->auth.require_pki = !cJSON_IsFalse(rp);
    cJSON_ArrayForEach(item, allow)
    {
        if (cfg->auth.n_allow >= ML_ALLOW_MAX)
        {
            break;                           /* the schema caps the array */
        }
        ml_sender_t *s = &cfg->auth.allow[cfg->auth.n_allow];
        if (parse_sender(item, cfg->auth.require_pki, s, err, err_len) != ESP_OK)
        {
            return ESP_ERR_INVALID_ARG;
        }
        for (int i = 0; i < cfg->auth.n_allow; i++)
        {
            if (cfg->auth.allow[i].node == s->node)
            {
                snprintf(err, err_len, "allow: node %s is listed twice",
                         str_of(item, "node"));
                return ESP_ERR_INVALID_ARG;
            }
        }
        cfg->auth.n_allow++;
    }

    const cJSON *v = cJSON_GetObjectItemCaseSensitive(settings, "enabled");
    cfg->enabled = cJSON_IsTrue(v);
    v = cJSON_GetObjectItemCaseSensitive(settings, "reply_refusals");
    cfg->reply_refusals = !cJSON_IsFalse(v);
    v = cJSON_GetObjectItemCaseSensitive(settings, "window_s");
    cfg->auth.window_s = cJSON_IsNumber(v) ? (uint32_t)v->valueint : 180;
    v = cJSON_GetObjectItemCaseSensitive(settings, "heartbeat_s");
    cfg->heartbeat_s = cJSON_IsNumber(v) ? (uint32_t)v->valueint : 300;
    snprintf(cfg->auth.open_cmds, sizeof(cfg->auth.open_cmds), "%s",
             str_of(settings, "open_cmds"));
    snprintf(cfg->auth.commands, sizeof(cfg->auth.commands), "%s",
             str_of(settings, "commands"));

    snprintf(cfg->report_to, sizeof(cfg->report_to), "%s",
             str_of(settings, "report_to"));
    snprintf(cfg->report_active, sizeof(cfg->report_active), "%s",
             str_of(settings, "report_active"));
    v = cJSON_GetObjectItemCaseSensitive(settings, "hop_limit");
    cfg->hop_limit = cJSON_IsNumber(v) ? (uint8_t)v->valueint : 0;
    v = cJSON_GetObjectItemCaseSensitive(settings, "report_retries");
    cfg->report_retries = cJSON_IsNumber(v) ? (uint8_t)v->valueint : 3;
    v = cJSON_GetObjectItemCaseSensitive(settings, "report_ack_s");
    cfg->report_ack_s = cJSON_IsNumber(v) ? (uint32_t)v->valueint : 60;
    v = cJSON_GetObjectItemCaseSensitive(settings, "report_port");
    cfg->report_port = cJSON_IsNumber(v) ? (uint32_t)v->valueint : 256;
    if (ml_report_port_refused(cfg->report_port, err, err_len))
    {
        return ESP_ERR_INVALID_ARG;
    }
    v = cJSON_GetObjectItemCaseSensitive(settings, "report_idle_s");
    cfg->report_idle_s = cJSON_IsNumber(v) ? (uint32_t)v->valueint : 0;
    if (!ml_rep_parse(str_of(settings, "report"), ML_TEXT_MAX, &cfg->rep, err,
                      err_len))
    {
        return ESP_ERR_INVALID_ARG;          /* err: "report: ..." below */
    }
    return ESP_OK;
}

/* v1 -> v2 (2026-12-10): the stricter rules would fail validation at boot
 * and the manager would answer with the defaults, wiping the section */
static void log_dropped(const char *name, const char *why)
{
    ESP_LOGW("mesh_link", "allow \"%s\" dropped at the upgrade: %s; GET "
             "/api/mesh lists a sender's key under recent", name, why);
}

static esp_err_t on_migrate(uint32_t from_version, cJSON *settings)
{
    return ml_settings_migrate_doc(from_version, settings, log_dropped)
           ? ESP_OK : ESP_ERR_INVALID_ARG;
}

static esp_err_t on_validate(const cJSON *settings, char *err, size_t err_len)
{
    static ml_config_t scratch EXT_RAM_BSS_ATTR;   /* validate is serialized */

    return parse_all(settings, &scratch, err, err_len);
}

static esp_err_t on_apply(const cJSON *settings)
{
    char err[96];

    if (parse_all(settings, &s_cfg, err, sizeof(err)) != ESP_OK)
    {
        return ESP_ERR_INVALID_ARG;          /* the manager falls back */
    }
    s_configured = true;
    return ESP_OK;
}

esp_err_t ml_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name = "mesh_link",
        .version = ML_SETTINGS_VERSION,
        .on_migrate = on_migrate,
        .fields = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply = on_apply,
        .on_validate = on_validate,
    };

    return settings_manager_register(&DESC);
}
