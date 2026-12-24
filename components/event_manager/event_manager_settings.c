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
 * @file event_manager_settings.c
 * @brief settings_manager descriptor for event_manager: field-table schema
 *        (source of truth for shape/ranges/defaults), on_validate (rule
 *        parse + registry checks), on_apply (parses into the boot-applied
 *        rule/timer tables). The engine half (event_manager.c) reads the
 *        applied config through the em_settings_* getters and owns all
 *        runtime state (rule states, timer handles).
 *
 *        2026-12-18: the boot is lenient where a PUT is strict. A rule whose
 *        `do` or `on` names nothing registered (an add-on that is gone, a
 *        component left out of the build) used to fail the whole document at
 *        the boot apply, and settings_manager then saved the defaults over
 *        every rule of the user. Now that rule loads off, flagged with its
 *        problem, and the rest of the set loads. A PUT still refuses it. And
 *        the rules can be held (event_manager_hold_rules(): recovery mode):
 *        they load, stay readable and editable, and none is armed.
 */
#include <stdio.h>
#include <string.h>

#include "esp_attr.h"
#include "esp_log.h"

#include "settings_manager.h"

#include "event_manager_private.h"

static const char *TAG = "event_manager";

/* clang-format off */
static const settings_field_t TIMER_ITEMS[] =
{
    SETTINGS_STR_REQ("name", 1, 15, ""),
    SETTINGS_INT_REQ("period_s", 1, 604800, 60),
};

/* Rules are free-form objects (validated by em_rules_parse in on_validate);
   the defaults REPLACE main_events.c (design §5): device events ->
   <prefix>/events via the async mqtt path, payload-compatible with the
   legacy glue. */
static const settings_field_t FIELDS[] =
{
    SETTINGS_BOOL ("enabled", true),
    SETTINGS_ARRAY("timers", EM_TIMERS_MAX, TIMER_ITEMS, NULL),
    /* payload values are JSON-in-JSON: the \" below is JSON's own string
       escaping (SETTINGS_JSON removed the C level) */
    SETTINGS_ARRAY_ANY("rules", EM_RULES_MAX,
        SETTINGS_JSON([
            {"name":"bump_event","on":"imu.bump","do":"mqtt.publish",
             "with":{"topic":"~/events","payload":
             "{\"event\":\"bump\",\"axes\":${axes},\"ts\":\"${time.iso}\"}"}},
            {"name":"motion_event","on":"imu.motion","do":"mqtt.publish",
             "with":{"topic":"~/events","payload":
             "{\"event\":\"motion_${state}\",\"ts\":\"${time.iso}\"}"}},
            {"name":"battery_event","on":"battery.threshold",
             "do":"mqtt.publish",
             "with":{"topic":"~/events","payload":
    "{\"event\":\"battery_${edge}\",\"voltage\":${volts},\"ts\":\"${time.iso}\"}"}}
        ])),
};
/* clang-format on */

static em_rule_t s_rules[EM_RULES_MAX] EXT_RAM_BSS_ATTR;
static int  s_n_rules;
static bool s_enabled = true; /* permissive pre-apply (boot-time publish) */

static em_timer_cfg_t s_timers[EM_TIMERS_MAX];
static int  s_n_timers;
static bool s_configured;
static const char *s_held; /* event_manager_hold_rules(): why */

const char *event_manager_rules_held(void)
{
    return s_held;
}

/* the rules this boot holds: none armed, the asleep count with them */
static void hold_now(void)
{
    int was_on = em_rules_hold_all(s_rules, s_n_rules);

    em_asleep_count_rules(0);
    ESP_LOGW(TAG, "rules held (%s): %d rule(s) loaded, %d of them on; none "
             "is armed", s_held, s_n_rules, was_on);
}

esp_err_t event_manager_hold_rules(const char *reason)
{
    event_manager_stats_t st;

    if (reason == NULL || reason[0] == '\0')
    {
        return ESP_ERR_INVALID_ARG;
    }

    if (event_manager_stats(&st) == ESP_OK && st.running)
    {
        return ESP_ERR_INVALID_STATE; /* before the start only */
    }

    bool first = (s_held == NULL);

    s_held = reason;

    if (first && s_configured)
    {
        hold_now(); /* applied already; else the apply holds them */
    }

    return ESP_OK;
}

bool em_settings_enabled(void)
{
    return s_enabled;
}

bool em_settings_is_configured(void)
{
    return s_configured;
}

const em_rule_t *em_settings_rules(void)
{
    return s_rules;
}

int em_rule_count(void)
{
    return s_n_rules;
}

const char *em_rule_name(int idx)
{
    return (idx >= 0 && idx < s_n_rules) ? s_rules[idx].name : "";
}

const em_timer_cfg_t *em_settings_timer_cfg(int idx)
{
    return (idx >= 0 && idx < s_n_timers) ? &s_timers[idx] : NULL;
}

int em_settings_timer_count(void)
{
    return s_n_timers;
}

/* ---- rule-table introspection (hot-source pre-filters) ------------------------------ */

int event_manager_rule_match_values(const char *selector, const char *key,
                                    char (*out)[64], int max)
{
    const em_rule_t *rules = em_settings_rules();
    int n = 0;

    for (int r = 0; r < em_rule_count() && n < max; r++)
    {
        if (!rules[r].enabled ||
            strcmp(rules[r].on, selector) != 0)
        {
            continue;
        }

        for (uint8_t m = 0; m < rules[r].n_match; m++)
        {
            if (strcmp(rules[r].match[m].key, key) == 0 &&
                !rules[r].match[m].is_num)
            {
                bool dup = false;

                for (int i = 0; i < n; i++)
                {
                    if (strcmp(out[i], rules[r].match[m].str) == 0)
                    {
                        dup = true;
                        break;
                    }
                }

                if (!dup && n < max)
                {
                    snprintf(out[n], 64, "%s", rules[r].match[m].str);
                    n++;
                }
            }
        }
    }

    return n;
}

static bool action_undoable(const char *name)
{
    const em_action_t *a = em_find_action(name);

    return a != NULL && a->undoable;
}

static bool action_known(const char *name)
{
    return em_find_action(name) != NULL;
}

static int action_class(const char *name)
{
    const em_action_t *a = em_find_action(name);

    return (a != NULL) ? (int)a->asleep : -1;
}

static esp_err_t on_validate(const cJSON *settings, char *err,
                             size_t err_len)
{
    static em_rule_t probe[EM_RULES_MAX] EXT_RAM_BSS_ATTR;
    int count = 0;

    esp_err_t rc = em_rules_parse(
        cJSON_GetObjectItemCaseSensitive(settings, "rules"), probe,
        EM_RULES_MAX, &count, err, err_len);

    if (rc != ESP_OK)
    {
        return rc;
    }

    /* registry-existence checks only when the registries are populated
       and only for a PUT: at the BOOT apply (the apply has not run yet) a
       rule that names nothing registered is loaded off by the apply instead,
       so that one stale name cannot cost the user every rule (2026-12-18) */
    bool boot = !s_configured;

    for (int i = 0; i < count && !boot; i++)
    {
        if (em_action_count() > 0 &&
            em_find_action(probe[i].action) == NULL)
        {
            snprintf(err, err_len, "%s: unknown action '%s'",
                     probe[i].name, probe[i].action);
            return ESP_ERR_INVALID_ARG;
        }

        if (em_source_count() > 0 && !em_selector_known(probe[i].on))
        {
            snprintf(err, err_len, "%s: unknown event '%s'",
                     probe[i].name, probe[i].on);
            return ESP_ERR_INVALID_ARG;
        }
    }

    /* `undo` only on actions that can reverse themselves (pure check, the
       registry lookup injected), skipped at the boot apply like the rest */
    /* at the boot the apply judges these per rule as well (a rule whose
       action changed under it loads off, the rest load) */
    if (em_action_count() > 0 && !boot)
    {
        rc = em_rules_validate_undo(probe, count, action_undoable, err,
                                    err_len);

        if (rc != ESP_OK)
        {
            return rc;
        }

        /* `asleep` and `wake_car` against what the action needs while the
           unit sleeps (2026-12-10), the same way */
        rc = em_rules_validate_asleep(probe, count, action_class, err,
                                      err_len);

        if (rc != ESP_OK)
        {
            return rc;
        }
    }

    return ESP_OK;
}

static esp_err_t on_apply(const cJSON *settings)
{
    const cJSON *v = cJSON_GetObjectItemCaseSensitive(settings,
                                                      "enabled");

    s_enabled = !cJSON_IsFalse(v);

    char err[96] = "";

    if (em_rules_parse(cJSON_GetObjectItemCaseSensitive(settings,
                                                        "rules"),
                       s_rules, EM_RULES_MAX, &s_n_rules, err,
                       sizeof(err)) != ESP_OK)
    {
        ESP_LOGE(TAG, "rules rejected at apply: %s", err);
        s_n_rules = 0;
    }

    /* the boot's leniency (the PUT's validator was strict): a rule whose
       `undo`, `asleep` or `wake_car` no longer fits its action loads off */
    if (!s_configured && em_action_count() > 0)
    {
        for (int i = 0; i < s_n_rules; i++)
        {
            char why[96];

            if (em_rules_validate_undo(&s_rules[i], 1, action_undoable, why,
                                       sizeof(why)) != ESP_OK ||
                em_rules_validate_asleep(&s_rules[i], 1, action_class, why,
                                         sizeof(why)) != ESP_OK)
            {
                s_rules[i].enabled = false;
                s_rules[i].problem = EM_RULE_REFUSED;
                ESP_LOGW(TAG, "rule loaded off: %s (the other rules load)",
                         why);
            }
        }
    }

    /* the boot's leniency: a rule naming nothing registered loads off */
    if (em_action_count() > 0 && em_source_count() > 0 &&
        em_rules_flag_unknown(s_rules, s_n_rules, action_known,
                              em_selector_known) > 0)
    {
        for (int i = 0; i < s_n_rules; i++)
        {
            char why[EM_SEL_LEN + 112];

            if (s_rules[i].problem != EM_RULE_OK &&
                em_rule_problem_text(&s_rules[i], NULL, why, sizeof(why)) > 0)
            {
                ESP_LOGW(TAG, "rule %s loaded off: %s (the other rules load)",
                         s_rules[i].name, why);
            }
        }
    }

    int asleep = 0;

    for (int i = 0; i < s_n_rules; i++)
    {
        asleep += (s_rules[i].enabled && s_rules[i].asleep) ? 1 : 0;
    }

    em_asleep_count_rules(asleep);

    if (s_held != NULL)
    {
        hold_now();
    }

    /* timers: store config; the engine arms them in start() (per-rule
       runtime state lives there too and is zero at boot: on_apply always
       runs before the engine's start()) */
    s_n_timers = 0;

    const cJSON *timers = cJSON_GetObjectItemCaseSensitive(settings,
                                                           "timers");
    const cJSON *t = NULL;

    cJSON_ArrayForEach(t, timers)
    {
        if (s_n_timers >= EM_TIMERS_MAX)
        {
            break;
        }

        const cJSON *name = cJSON_GetObjectItemCaseSensitive(t, "name");
        const cJSON *per = cJSON_GetObjectItemCaseSensitive(t,
                                                            "period_s");

        if (cJSON_IsString(name) && cJSON_IsNumber(per))
        {
            em_timer_cfg_t *tm = &s_timers[s_n_timers++];

            snprintf(tm->name, sizeof(tm->name), "%s",
                     name->valuestring);
            tm->period_s = (uint32_t)per->valuedouble;
        }
    }

    s_configured = true;
    return ESP_OK;
}

esp_err_t em_settings_register(void)
{
    static const settings_descriptor_t DESC =
    {
        .name        = "event_manager",
        .version     = 1,
        .fields      = FIELDS,
        .field_count = sizeof(FIELDS) / sizeof(FIELDS[0]),
        .on_apply    = on_apply,
        .on_validate = on_validate,
    };

    return settings_manager_register(&DESC);
}
