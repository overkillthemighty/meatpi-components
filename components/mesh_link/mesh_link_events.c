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
 * @file mesh_link_events.c
 * @brief event_manager glue: `mesh.cmd`, `mesh.refused` and `mesh.send`.
 *
 * A rule decides what a command does:
 *   {"on":"mesh.cmd","match":{"cmd":"STATUS"},"do":"mesh.send",
 *    "with":{"to":"${from}","text":"SOC ${autopid.SOC}%"}}
 *   {"on":"mesh.cmd","match":{"cmd":"LOCK"},"script":"volt_lock"}
 * More commands than rules (the table holds 16): ONE rule pipes every
 * command into a script named after it,
 *   {"on":"mesh.cmd","do":"script.run","with":{"name":"mesh_${cmd}"}}
 * and the script answers with the Berry bindings registered here:
 *   mesh_reply(text)      -> DM to the sender of the last accepted command
 *   mesh_send(to, text)   -> DM to "!hex", a decimal node, an allow name
 * (text up to 200 bytes; true when sent, nil when not). The script sees the
 * command as evt_cmd, evt_args, evt_from, evt_sender, evt_t, evt_pki, and
 * any template value with value("autopid.SOC").
 */
#include <stdio.h>
#include <string.h>

#include "event_manager.h"
#include "script_engine.h"

#include "mesh_link.h"
#include "mesh_link_private.h"

void ml_events_cmd(const char *from, const char *sender, const ml_cmd_t *cmd,
                   bool pki)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "mesh");
    snprintf(ev.name, sizeof(ev.name), "cmd");
    ev.kv[0] = em_kv_str("from", from);
    ev.kv[1] = em_kv_str("sender", sender);
    ev.kv[2] = em_kv_str("cmd", cmd->cmd);
    ev.kv[3] = em_kv_str("args", cmd->args);
    ev.kv[4] = em_kv_i64("t", cmd->t);
    ev.kv[5] = em_kv_bool("pki", pki);
    ev.n = 6;
    (void)event_manager_publish(&ev);
}

void ml_events_refused(const char *from, const char *sender, const char *cmd,
                       const char *reason)
{
    em_event_t ev = { 0 };

    snprintf(ev.source, sizeof(ev.source), "mesh");
    snprintf(ev.name, sizeof(ev.name), "refused");
    ev.kv[0] = em_kv_str("from", from);
    ev.kv[1] = em_kv_str("sender", sender);
    ev.kv[2] = em_kv_str("cmd", cmd);
    ev.kv[3] = em_kv_str("reason", reason);
    ev.n = 4;
    (void)event_manager_publish(&ev);
}

static esp_err_t act_send(const cJSON *with, const em_event_t *ev)
{
    (void)ev;

    const cJSON *to = cJSON_GetObjectItemCaseSensitive(with, "to");
    const cJSON *text = cJSON_GetObjectItemCaseSensitive(with, "text");
    const cJSON *ack = cJSON_GetObjectItemCaseSensitive(with, "ack");

    if (!cJSON_IsString(to) || !cJSON_IsString(text))
    {
        return ESP_ERR_INVALID_ARG;
    }
    return mesh_link_send(to->valuestring, text->valuestring,
                          cJSON_IsTrue(ack), NULL);
}

static esp_err_t bind_reply(const char *text, const char *unused, char *out,
                            size_t out_len)
{
    (void)unused;
    (void)out;
    (void)out_len;
    if (text == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return mesh_link_send("last", text, false, NULL);
}

/* mesh_report([to]) -> "sent 77 B seq 12", nil when not sent */
static esp_err_t bind_report(const char *to, const char *unused, char *out,
                             size_t out_len)
{
    (void)unused;
    size_t len = 0;
    uint16_t seq = 0;
    esp_err_t err = ml_report_send(to, &len, &seq);

    if (err == ESP_OK)
    {
        snprintf(out, out_len, "sent %u B seq %u", (unsigned)len, (unsigned)seq);
    }
    return err;
}

static esp_err_t act_report(const cJSON *with, const em_event_t *ev)
{
    (void)ev;
    const cJSON *to = cJSON_GetObjectItemCaseSensitive(with, "to");

    /* the scheduled path: paced by report_idle_s while the car is idle */
    return ml_report_scheduled(cJSON_IsString(to) ? to->valuestring : NULL);
}

static esp_err_t bind_send(const char *to, const char *text, char *out,
                           size_t out_len)
{
    (void)out;
    (void)out_len;
    if (to == NULL || text == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }
    return mesh_link_send(to, text, false, NULL);
}

/* The "mesh" status (a ready node session) and the value `${mesh.node}`
 * (2026-12-15). This add-on registers them itself: a build without mesh_link
 * has neither. */
static volatile uint8_t s_ready_edge;

static bool read_ready(void)
{
    return mesh_link_session(NULL, 0);
}

static esp_err_t read_node(const char *name, char *out, size_t len)
{
    char node[16];

    (void)name;
    (void)mesh_link_session(node, sizeof(node));
    snprintf(out, len, "%s", node);
    return ESP_OK;
}

void ml_events_ready(bool ready)
{
    if (event_manager_status_edge(&s_ready_edge, ready))
    {
        event_manager_status_changed("mesh");
    }
}

void ml_events_register(void)
{
    static const em_key_decl_t CMD_KEYS[] =
    {
        { "from", EM_VAL_STR },
        { "sender", EM_VAL_STR },
        { "cmd", EM_VAL_STR },
        { "args", EM_VAL_STR },
        { "t", EM_VAL_I64 },
        { "pki", EM_VAL_BOOL },
    };
    static const em_key_decl_t REFUSED_KEYS[] =
    {
        { "from", EM_VAL_STR },
        { "sender", EM_VAL_STR },
        { "cmd", EM_VAL_STR },
        { "reason", EM_VAL_STR },
    };
    static const em_source_decl_t CMD =
    {
        .source = "mesh", .name = "cmd",
        .description = "an authenticated command DM from an allowed mesh "
                       "sender (cmd upper-case, args, t = its epoch or 0)",
        .keys = CMD_KEYS, .n_keys = 6,
    };
    static const em_source_decl_t REFUSED =
    {
        .source = "mesh", .name = "refused",
        .description = "an allowed sender's DM the gate refused (reason: "
                       "not_pki, wrong_key, stale, replay, ...)",
        .keys = REFUSED_KEYS, .n_keys = 4,
    };
    static const em_action_t SEND =
    {
        .name = "mesh.send",
        .params_schema =
            "{\"type\":\"object\",\"properties\":{"
            "\"to\":{\"type\":\"string\",\"minLength\":1,\"maxLength\":15},"
            "\"text\":{\"type\":\"string\",\"minLength\":1},"
            "\"ack\":{\"type\":\"boolean\"}},"
            "\"required\":[\"to\",\"text\"]}",
        .run = act_send,
        .blocking = true,              /* USB write under a lock: off the
                                          dispatcher */
    };

    (void)event_manager_declare_source(&CMD);
    (void)event_manager_declare_source(&REFUSED);
    static const em_action_t REPORT =
    {
        .name = "mesh.report",
        .params_schema =
            "{\"type\":\"object\",\"properties\":{"
            "\"to\":{\"type\":\"string\",\"maxLength\":15}}}",
        .run = act_report,
        .blocking = true,
    };

    (void)event_manager_register_action(&SEND);
    (void)event_manager_register_action(&REPORT);
    (void)event_manager_register_status("mesh", "Meshtastic radio ready",
                                        read_ready);
    (void)event_manager_register_value("mesh.node", read_node);
    (void)script_engine_register_text_binding("mesh_reply", bind_reply);
    (void)script_engine_register_text_binding("mesh_send", bind_send);
    (void)script_engine_register_text_binding("mesh_report", bind_report);
}
