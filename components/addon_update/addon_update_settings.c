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
 * @file addon_update_settings.c
 * @brief settings_manager descriptor for addon_update, section
 *        `addons_update` (not `addon_update`: addon_manager owns
 *        `addon_<word>` for an add-on whose id is `<word>`), schema version
 *        1, reboot-to-apply (2026-12-30): the field table, on_validate (the
 *        channel word, the address rules, the certificate set's name),
 *        on_apply (the boot-applied config and the console command behind
 *        `cli`). An empty channel, base_url and cert_set mean "the firmware
 *        updater's".
 */
#include "addon_update_private.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "settings_manager.h"

static const char *TAG = ADU_TAG;

/* clang-format off */
static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL("enabled",          true),
    SETTINGS_STR ("channel",          8,   ""),
    SETTINGS_INT ("check_interval_h", 1, 168, 24),
    SETTINGS_STR ("base_url",         128, ""),
    SETTINGS_STR ("cert_set",         24,  ""),
    SETTINGS_BOOL("cli",              true),
};
/* clang-format on */

static adu_config_t s_cfg EXT_RAM_BSS_ATTR;
static bool s_configured;

static const char *str_of(const cJSON *o, const char *key, const char *def)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(o, key);

    return (cJSON_IsString(v) && v->valuestring != NULL) ? v->valuestring : def;
}

static bool cert_set_name_ok(const char *s)
{
    for (; *s != '\0'; s++)
    {
        unsigned char c = (unsigned char)*s;

        if (!(islower(c) || isdigit(c) || c == '_' || c == '-'))
        {
            return false;
        }
    }

    return true;
}

/** Empty channel, or stable / beta / alfa. Empty base_url, or
 *  http(s)://host/... with a trailing slash.
 *
 *  Plain http is NOT refused here, on purpose (as fw_update's base_url): this
 *  check runs at every start too, and a refusal there throws every setting of
 *  the component back to its default. A device that has a plain http address
 *  stored keeps it as typed; nothing is asked over it (`not_https`), the
 *  status says so. */
static esp_err_t check(const cJSON *settings, char *err, size_t err_len)
{
    const char *channel = str_of(settings, "channel", "");
    const char *base = str_of(settings, "base_url", "");
    const char *cert = str_of(settings, "cert_set", "");

    if (channel[0] != '\0' && adu_channel_from_str(channel) < 0)
    {
        snprintf(err, err_len, "channel must be stable, beta or alfa, or empty "
                 "for the firmware updater's channel");
        return ESP_ERR_INVALID_ARG;
    }

    if (base[0] != '\0' && !adu_base_url_valid(base, NULL))
    {
        snprintf(err, err_len, "base_url must be empty (the firmware updater's "
                 "address) or http(s)://host/... ending with a slash, up to 128 "
                 "printable ASCII characters");
        return ESP_ERR_INVALID_ARG;
    }

    if (!cert_set_name_ok(cert))
    {
        snprintf(err, err_len, "cert_set: a-z, 0-9, _ and - only, up to 24 "
                 "characters");
        return ESP_ERR_INVALID_ARG;
    }

    return ESP_OK;
}

static esp_err_t on_validate(const cJSON *settings, char *err, size_t err_len)
{
    return check(settings, err, err_len);
}

static esp_err_t on_apply(const cJSON *settings)
{
    char err[160] = "";
    esp_err_t rc = check(settings, err, sizeof(err));

    if (rc != ESP_OK)
    {
        ESP_LOGW(TAG, "stored settings rejected: %s", err);
        return rc; /* the manager retries with defaults */
    }

    const cJSON *v;
    adu_config_t c;
    bool http = false;

    memset(&c, 0, sizeof(c));
    v = cJSON_GetObjectItemCaseSensitive(settings, "enabled");
    c.enabled = !cJSON_IsFalse(v);
    c.channel = adu_channel_from_str(str_of(settings, "channel", ""));

    v = cJSON_GetObjectItemCaseSensitive(settings, "check_interval_h");
    c.check_interval_h = cJSON_IsNumber(v) ? (uint32_t)v->valuedouble : 24U;

    if (c.check_interval_h < 1U || c.check_interval_h > 168U)
    {
        c.check_interval_h = 24U;
    }

    snprintf(c.base_url, sizeof(c.base_url), "%s", str_of(settings, "base_url", ""));
    snprintf(c.cert_set, sizeof(c.cert_set), "%s", str_of(settings, "cert_set", ""));

    if (c.base_url[0] != '\0' && adu_base_url_valid(c.base_url, &http) && http)
    {
        /* kept as stored, not used: said here once, not at every check */
        ESP_LOGW(TAG, "base_url is plain http: add-on updates go over https "
                 "only, nothing is asked over this address");
    }

    s_cfg = c;
    s_configured = true;

    /* CLI ownership: settings-gated self-registration (standard 6b) */
    if (!cJSON_IsFalse(cJSON_GetObjectItemCaseSensitive(settings, "cli")))
    {
        static bool s_cli_registered;

        if (!s_cli_registered && addon_update_register_cli() == ESP_OK)
        {
            s_cli_registered = true;
        }
    }

    return ESP_OK;
}

esp_err_t adu_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name        = "addons_update",
        .version     = 1,
        .fields      = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply    = on_apply,
        .on_validate = on_validate,
    };

    return settings_manager_register(&DESC);
}

const adu_config_t *adu_settings_config(void)
{
    return &s_cfg;
}

bool adu_settings_is_configured(void)
{
    return s_configured;
}
