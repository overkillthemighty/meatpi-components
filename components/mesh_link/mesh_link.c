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
 * @file mesh_link.c
 * @brief The node session and the command path (one PSRAM-stacked task).
 *
 * Session: when a device is bound on the USB port, send want_config_id
 * 69420 (config without the NodeDB: ~1.7 KB, measured on 2.8.1), learn our
 * node number from my_info, READY at config_complete; again on `rebooted`,
 * on a re-attach, or 10 s without config_complete. A heartbeat every
 * heartbeat_s keeps the API session alive. Every text DM to our node goes
 * through the gate (mesh_link_auth.c): accepted -> `mesh.cmd`; refused by
 * an allowed sender -> `mesh.refused` and (reply_refusals) a one-line DM
 * back; a stranger gets nothing. The node streams ALL mesh traffic to its
 * client (30-45 packets / 90 s on the bench); everything else is counted
 * and dropped by the decoder's tag skip.
 *
 * No flash access anywhere (PSRAM stack, standard section 2), no heap per
 * packet, nothing persisted at runtime.
 */
#include "mesh_link.h"

#include <stdio.h>
#include <string.h>
#include <time.h>

#include "esp_attr.h"
#include "esp_log.h"
#include "esp_random.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/queue.h"
#include "freertos/semphr.h"
#include "freertos/task.h"

#include "bridge_manager.h"
#include "log_manager.h"
#include "rtc_manager.h"
#include "usb_acm_cli.h"

#include "mesh_link_pb.h"
#include "mesh_link_private.h"

static const char *TAG = "mesh_link";

#define ML_STACK        6144
#define ML_PRIO         5
#define ML_RXQ_LEN      24
#define ML_HS_RETRY_US  (10LL * 1000 * 1000)
#define ML_GAP_US       ((int64_t)ML_GAP_MS * 1000)
#define ML_STEP_S       5    /* a wall-clock jump bigger than this = a step */

typedef enum
{
    ST_OFF = 0,
    ST_WAIT_PORT,
    ST_HANDSHAKE,
    ST_READY,
} ml_state_t;

typedef struct
{
    int64_t  at_us;
    uint32_t from;
    uint32_t id;
    bool     pki;
    uint8_t  key[32];
    uint8_t  key_len;
    char     cmd[ML_WORD_MAX];
    uint8_t  verdict;
} ml_recent_t;

typedef struct
{
    uint32_t frames;
    uint32_t decode_errors;
    uint32_t packets;
    uint32_t dms;
    uint32_t accepted;
    uint32_t refused;
    uint32_t strangers;
    uint32_t unproven;
    uint32_t sent;
    uint32_t send_errors;
    uint32_t handshakes;
    uint32_t heartbeats;
} ml_stats_t;

static bool s_started;
static volatile ml_state_t s_state;
static volatile uint32_t s_my_node;
static volatile uint32_t s_last_sender;
static int64_t s_hs_at_us;
static int64_t s_last_tx_us;
static int64_t s_last_rx_us;
static int64_t s_wall_off;          /* time(NULL) - uptime_s at the last check */
static uint32_t s_rxq_full;         /* times the RX queue was found full      */

/* DMs held until a confirmed quiet gap (ml_stream_confirm) */
#define ML_PENDING_MAX 4
typedef struct
{
    uint16_t len;
    uint32_t epoch;
    uint8_t  body[ML_FRAME_MAX];
} ml_pending_t;

static ml_pending_t s_pending[ML_PENDING_MAX] EXT_RAM_BSS_ATTR;
static uint8_t s_n_pending;
static uint32_t s_voided;           /* held DMs dropped: alignment lost      */
static uint32_t s_pending_full;     /* DMs dropped: more than 4 per burst   */

static ml_auth_state_t s_auth EXT_RAM_BSS_ATTR;
static ml_stream_t s_stream EXT_RAM_BSS_ATTR;
static ml_fromradio_t s_fr EXT_RAM_BSS_ATTR;
static ml_stats_t s_stats EXT_RAM_BSS_ATTR;
static ml_recent_t s_recent[ML_RECENT_MAX] EXT_RAM_BSS_ATTR;
static uint8_t s_recent_next;

static QueueHandle_t s_rxq;
static StaticQueue_t s_rxq_buf;
static uint8_t s_rxq_store[ML_RXQ_LEN * sizeof(bridge_chunk_t)] EXT_RAM_BSS_ATTR;

/* s_tx_lock guards the frame buffer and the write; s_lock the recent ring */
static SemaphoreHandle_t s_tx_lock;
static StaticSemaphore_t s_tx_lock_buf;
static SemaphoreHandle_t s_lock;
static StaticSemaphore_t s_lock_buf;
static uint8_t s_tx_frame[ML_FRAME_MAX + 4] EXT_RAM_BSS_ATTR;

static TaskHandle_t s_task;
static StaticTask_t s_tcb;
EXT_RAM_BSS_ATTR static StackType_t s_stack[ML_STACK];

/* ---- TX --------------------------------------------------------------------- */

static esp_err_t write_frame(size_t n)
{
    esp_err_t err = (n > 0) ? usb_acm_cli_write(s_tx_frame, n) : ESP_ERR_NO_MEM;

    if (err == ESP_OK)
    {
        s_last_tx_us = esp_timer_get_time();
    }
    return err;
}

/* cut at <= ML_TEXT_MAX bytes without splitting a UTF-8 sequence */
static size_t utf8_cut(const char *s, size_t len)
{
    if (len <= ML_TEXT_MAX)
    {
        return len;
    }
    len = ML_TEXT_MAX;
    while (len > 0 && ((uint8_t)s[len] & 0xC0) == 0x80)
    {
        len--;
    }
    return len;
}

static esp_err_t send_text_to(uint32_t to, const char *text, bool want_ack,
                              uint32_t *id_out)
{
    if (s_state != ST_READY || s_tx_lock == NULL)
    {
        return ESP_ERR_INVALID_STATE;
    }

    uint32_t id = (esp_random() & 0x7FFFFFFFu) | 1u;
    size_t len = utf8_cut(text, strlen(text));

    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    size_t n = ml_pb_frame_text(to, id, 0, want_ack, text, len, s_tx_frame,
                                sizeof(s_tx_frame));
    esp_err_t err = write_frame(n);
    xSemaphoreGive(s_tx_lock);

    if (err == ESP_OK)
    {
        s_stats.sent++;
        if (id_out != NULL)
        {
            *id_out = id;
        }
    }
    else
    {
        s_stats.send_errors++;
    }
    return err;
}

static void send_session_frame(bool want_config)
{
    xSemaphoreTake(s_tx_lock, portMAX_DELAY);
    size_t n = want_config
               ? ml_pb_frame_want_config(ML_WANT_NO_NODES, s_tx_frame,
                                         sizeof(s_tx_frame))
               : ml_pb_frame_heartbeat(s_tx_frame, sizeof(s_tx_frame));
    (void)write_frame(n);
    xSemaphoreGive(s_tx_lock);
}

/* never resets the reassembler: only a quiet gap may (ml_stream_gap) */
static void start_handshake(void)
{
    s_state = ST_HANDSHAKE;
    s_hs_at_us = esp_timer_get_time();
    s_stats.handshakes++;
    send_session_frame(true);
    ESP_LOGD(TAG, "want_config sent");
}

/* ---- RX --------------------------------------------------------------------- */

static void remember(const ml_packet_t *p, const ml_cmd_t *c, ml_verdict_t v)
{
    xSemaphoreTake(s_lock, portMAX_DELAY);
    ml_recent_t *r = &s_recent[s_recent_next];
    s_recent_next = (uint8_t)((s_recent_next + 1) % ML_RECENT_MAX);
    r->at_us = esp_timer_get_time();
    r->from = p->from;
    r->id = p->id;
    r->pki = p->pki;
    r->key_len = p->pubkey_len;
    memcpy(r->key, p->pubkey, sizeof(r->key));
    snprintf(r->cmd, sizeof(r->cmd), "%s", c->cmd);
    r->verdict = (uint8_t)v;
    xSemaphoreGive(s_lock);
}

static void on_dm(const ml_packet_t *p)
{
    const ml_config_t *cfg = ml_settings_config();
    ml_cmd_t cmd;
    bool clock_ok = rtc_manager_time_valid();
    ml_verdict_t v = ml_auth_check(&cfg->auth, &s_auth, p, s_my_node,
                                   (int64_t)time(NULL), clock_ok, &cmd);

    if (v == ML_V_IGNORE)
    {
        return;
    }

    char from[12];
    ml_node_str(p->from, from, sizeof(from));
    s_stats.dms++;
    remember(p, &cmd, v);

    if (v == ML_V_STRANGER)
    {
        s_stats.strangers++;
        ESP_LOGD(TAG, "DM from %s (not allowed): dropped", from);
        return;
    }

    /* not PKI / not the pinned key: the sender is NOT proven (anyone can
     * put an allowed `from` on a channel packet), so no reply, no event,
     * no WARN: only the counter and the recent list (review 2026-12-09) */
    if (v == ML_V_NOT_PKI || v == ML_V_KEY)
    {
        s_stats.unproven++;
        ESP_LOGD(TAG, "DM claiming %s: %s, dropped", from, ml_verdict_word(v));
        return;
    }

    const char *sender = cfg->auth.allow[cmd.sender].name;

    if (v == ML_V_ACCEPT)
    {
        s_stats.accepted++;
        s_last_sender = p->from;
        ESP_LOGI(TAG, "%s from %s (%s)", cmd.cmd, sender, from);
        ml_events_cmd(from, sender, &cmd, p->pki);
        return;
    }

    s_stats.refused++;
    ESP_LOGW(TAG, "%s from %s refused: %s", cmd.cmd[0] ? cmd.cmd : "?", sender,
             ml_verdict_word(v));
    ml_events_refused(from, sender, cmd.cmd, ml_verdict_word(v));
    /* stale / replay / before_boot are what a rebroadcast of a captured
     * genuine packet produces: answering would let anyone make the car
     * transmit on demand, so those stay silent (re-review 2026-12-09) */
    if (cfg->reply_refusals && v != ML_V_STALE && v != ML_V_REPLAY &&
        v != ML_V_BEFORE_BOOT)
    {
        char reply[64];
        snprintf(reply, sizeof(reply), "%s refused: %s",
                 cmd.cmd[0] ? cmd.cmd : "?", ml_verdict_word(v));
        (void)send_text_to(p->from, reply, false, NULL);
    }
}

static void hold(const uint8_t *body, size_t len)
{
    if (s_n_pending >= ML_PENDING_MAX)
    {
        s_pending_full++;
        return;
    }
    ml_pending_t *p = &s_pending[s_n_pending++];
    p->len = (uint16_t)len;
    p->epoch = s_stream.epoch;
    memcpy(p->body, body, len);
}

/* at a quiet gap, BEFORE ml_stream_gap(): run the held DMs whose alignment
 * held to the end of the burst; void the rest */
static void release_held(void)
{
    for (uint8_t i = 0; i < s_n_pending; i++)
    {
        ml_pending_t *p = &s_pending[i];
        if (!ml_stream_confirm(&s_stream, p->epoch) ||
            !ml_pb_decode(p->body, p->len, &s_fr) || s_fr.kind != ML_FR_PACKET)
        {
            s_voided++;
            continue;
        }
        on_dm(&s_fr.pkt);
    }
    s_n_pending = 0;
}

static void on_frame(const uint8_t *body, size_t len)
{
    s_stats.frames++;
    if (!ml_pb_decode(body, len, &s_fr))
    {
        s_stats.decode_errors++;
        ml_stream_lost(&s_stream);           /* a bad frame = bad alignment */
        return;
    }

    switch (s_fr.kind)
    {
        case ML_FR_MY_INFO:
            if (s_state == ST_HANDSHAKE)     /* never rewritten mid-session */
            {
                s_my_node = s_fr.value;
            }
            break;
        case ML_FR_CONFIG_COMPLETE:
            if (s_fr.value == ML_WANT_NO_NODES && s_state == ST_HANDSHAKE)
            {
                char n[12];
                ml_node_str(s_my_node, n, sizeof(n));
                s_state = ST_READY;
                ESP_LOGI(TAG, "node %s ready", n);
            }
            break;
        case ML_FR_REBOOTED:
            ESP_LOGI(TAG, "node rebooted: new session");
            start_handshake();
            break;
        case ML_FR_PACKET:
            s_stats.packets++;
            /* only a READY session's packets reach the gate */
            if (s_state == ST_READY && s_my_node != 0 &&
                s_fr.pkt.to == s_my_node && s_fr.pkt.portnum == ML_PORT_TEXT)
            {
                hold(body, len);
            }
            break;
        default:
            break;
    }
}

/* boot_epoch = the first valid clock, moved to "now" by every later clock
 * step (an RTC that was behind at boot would otherwise leave it too early,
 * and a command captured before the reboot would pass; review 2026-12-09) */
static void track_clock(int64_t now_us)
{
    if (!rtc_manager_time_valid())
    {
        return;
    }

    int64_t wall = (int64_t)time(NULL);
    int64_t off = wall - now_us / 1000000;

    if (s_auth.boot_epoch == 0)
    {
        s_auth.boot_epoch = wall;
    }
    else if (off - s_wall_off > ML_STEP_S || s_wall_off - off > ML_STEP_S)
    {
        s_auth.boot_epoch = wall;
        ESP_LOGI(TAG, "clock stepped: commands older than now refused");
    }
    s_wall_off = off;
}

static void task(void *arg)
{
    (void)arg;
    bridge_chunk_t c;
    bool was_up = false;

    while (s_started)
    {
        const ml_config_t *cfg = ml_settings_config();
        bool up = usb_acm_cli_connected();
        int64_t now = esp_timer_get_time();

        track_clock(now);

        if (!up)
        {
            s_state = ST_WAIT_PORT;
            ml_stream_lost(&s_stream);
            s_last_rx_us = now;              /* a gap counts from here */
        }
        else if (!was_up ||
                 (s_state == ST_HANDSHAKE && now - s_hs_at_us > ML_HS_RETRY_US))
        {
            start_handshake();
        }
        else if (s_state == ST_READY &&
                 now - s_last_tx_us > (int64_t)cfg->heartbeat_s * 1000000LL)
        {
            send_session_frame(false);
            s_stats.heartbeats++;
        }
        was_up = up;

        /* a full queue means usb_acm_cli may have dropped a chunk (it never
         * blocks): alignment can no longer be trusted */
        if (uxQueueMessagesWaiting(s_rxq) >= ML_RXQ_LEN)
        {
            s_rxq_full++;
            ml_stream_lost(&s_stream);
            s_last_rx_us = esp_timer_get_time();
        }
        if (xQueueReceive(s_rxq, &c, pdMS_TO_TICKS(100)) != pdTRUE)
        {
            /* a quiet line is a frame boundary: (re)sync there, only there */
            if (up && esp_timer_get_time() - s_last_rx_us >= ML_GAP_US)
            {
                release_held();
                ml_stream_gap(&s_stream);
            }
            continue;
        }
        s_last_rx_us = esp_timer_get_time();
        for (uint16_t i = 0; i < c.len && i < sizeof(c.data); i++)
        {
            size_t n = ml_stream_byte(&s_stream, c.data[i]);
            if (n > 0)
            {
                on_frame(s_stream.r.body, n);
            }
        }
    }

    ESP_LOGI(TAG, "task exit, stack headroom %u B",
             (unsigned)uxTaskGetStackHighWaterMark(NULL));
    s_task = NULL;
    vTaskDelete(NULL);
}

/* ---- shared with events / HTTP ------------------------------------------- */

bool ml_resolve_to(const char *s, uint32_t *node)
{
    if (s == NULL)
    {
        return false;
    }
    if (strcmp(s, "last") == 0)
    {
        *node = s_last_sender;
        return *node != 0;
    }
    if (ml_parse_node(s, node))
    {
        return true;
    }

    const ml_config_t *cfg = ml_settings_config();
    for (int i = 0; i < cfg->auth.n_allow; i++)
    {
        if (strcmp(cfg->auth.allow[i].name, s) == 0)
        {
            *node = cfg->auth.allow[i].node;
            return true;
        }
    }
    return false;
}

esp_err_t mesh_link_send(const char *to, const char *text, bool want_ack,
                         uint32_t *id_out)
{
    uint32_t node;

    if (text == NULL || !ml_resolve_to(to, &node))
    {
        return ESP_ERR_INVALID_ARG;
    }
    return send_text_to(node, text, want_ack, id_out);
}

static const char *state_word(ml_state_t s)
{
    switch (s)
    {
        case ST_WAIT_PORT: return "wait_port";
        case ST_HANDSHAKE: return "handshake";
        case ST_READY:     return "ready";
        default:           return "off";
    }
}

void ml_status_json(cJSON *o)
{
    const ml_config_t *cfg = ml_settings_config();
    char n[12];
    char hex[65];

    cJSON_AddBoolToObject(o, "enabled", cfg->enabled);
    cJSON_AddStringToObject(o, "state", state_word(s_state));
    ml_node_str(s_my_node, n, sizeof(n));
    cJSON_AddStringToObject(o, "node", s_my_node ? n : "");
    cJSON_AddBoolToObject(o, "clock_valid", rtc_manager_time_valid());
    cJSON_AddNumberToObject(o, "boot_epoch", (double)s_auth.boot_epoch);
    cJSON_AddNumberToObject(o, "allowed", cfg->auth.n_allow);

    cJSON *st = cJSON_AddObjectToObject(o, "stats");
    cJSON_AddNumberToObject(st, "frames", s_stats.frames);
    cJSON_AddNumberToObject(st, "decode_errors", s_stats.decode_errors);
    cJSON_AddBoolToObject(st, "synced", s_stream.synced);
    cJSON_AddNumberToObject(st, "desyncs", s_stream.desyncs);
    cJSON_AddNumberToObject(st, "discarded_bytes", s_stream.discarded);
    cJSON_AddNumberToObject(st, "rxq_full", s_rxq_full);
    cJSON_AddNumberToObject(st, "held_voided", s_voided);
    cJSON_AddNumberToObject(st, "held_full", s_pending_full);
    cJSON_AddNumberToObject(st, "packets", s_stats.packets);
    cJSON_AddNumberToObject(st, "dms", s_stats.dms);
    cJSON_AddNumberToObject(st, "accepted", s_stats.accepted);
    cJSON_AddNumberToObject(st, "refused", s_stats.refused);
    cJSON_AddNumberToObject(st, "strangers", s_stats.strangers);
    cJSON_AddNumberToObject(st, "unproven", s_stats.unproven);
    cJSON_AddNumberToObject(st, "sent", s_stats.sent);
    cJSON_AddNumberToObject(st, "send_errors", s_stats.send_errors);
    cJSON_AddNumberToObject(st, "handshakes", s_stats.handshakes);
    cJSON_AddNumberToObject(st, "heartbeats", s_stats.heartbeats);

    /* the last DMs to our node, newest first; the full sender key so it
     * can be pinned in `allow` (public keys are not secret) */
    cJSON *rec = cJSON_AddArrayToObject(o, "recent");
    int64_t now = esp_timer_get_time();

    xSemaphoreTake(s_lock, portMAX_DELAY);
    for (int k = 1; k <= ML_RECENT_MAX; k++)
    {
        const ml_recent_t *r =
            &s_recent[(s_recent_next + ML_RECENT_MAX - k) % ML_RECENT_MAX];
        if (r->at_us == 0)
        {
            continue;
        }
        cJSON *e = cJSON_CreateObject();
        ml_node_str(r->from, n, sizeof(n));
        cJSON_AddNumberToObject(e, "age_s", (double)((now - r->at_us) / 1000000));
        cJSON_AddStringToObject(e, "from", n);
        cJSON_AddNumberToObject(e, "id", r->id);
        cJSON_AddBoolToObject(e, "pki", r->pki);
        hex[0] = '\0';
        for (int i = 0; i < r->key_len && i < 32; i++)
        {
            snprintf(hex + 2 * i, 3, "%02x", r->key[i]);
        }
        cJSON_AddStringToObject(e, "key", hex);
        cJSON_AddStringToObject(e, "cmd", r->cmd);
        cJSON_AddStringToObject(e, "verdict", ml_verdict_word((ml_verdict_t)r->verdict));
        cJSON_AddItemToArray(rec, e);
    }
    xSemaphoreGive(s_lock);
}

/* ---- lifecycle --------------------------------------------------------------- */

esp_err_t mesh_link_init(void)
{
    static const log_descriptor_t LOG_DESC = { "mesh_link", ESP_LOG_INFO };

    (void)log_manager_register(&LOG_DESC);
    s_tx_lock = xSemaphoreCreateMutexStatic(&s_tx_lock_buf);
    s_lock = xSemaphoreCreateMutexStatic(&s_lock_buf);
    s_rxq = xQueueCreateStatic(ML_RXQ_LEN, sizeof(bridge_chunk_t), s_rxq_store,
                               &s_rxq_buf);
    ml_auth_state_init(&s_auth);
    ml_stream_init(&s_stream);
    ml_events_register();
    (void)ml_http_register();
    return ml_settings_register();
}

esp_err_t mesh_link_start(void)
{
    const ml_config_t *cfg = ml_settings_config();

    if (!ml_settings_is_configured())
    {
        return ESP_ERR_INVALID_STATE;
    }
    if (s_started)
    {
        return ESP_OK;
    }
    if (s_task != NULL)
    {
        return ESP_ERR_INVALID_STATE;        /* a stopped task still exiting */
    }
    if (!cfg->enabled)
    {
        ESP_LOGI(TAG, "disabled by settings");
        return ESP_OK;
    }

    esp_err_t err = usb_acm_cli_tap(s_rxq);
    if (err != ESP_OK)
    {
        ESP_LOGE(TAG, "no tap on the USB serial port (%s): both slots taken?",
                 esp_err_to_name(err));
        return err;
    }

    s_started = true;
    s_state = ST_WAIT_PORT;
    s_task = xTaskCreateStatic(task, "mesh_link", ML_STACK, NULL, ML_PRIO,
                               s_stack, &s_tcb);
    ESP_LOGI(TAG, "started (%u allowed sender%s, PKI %s, window %u s)",
             (unsigned)cfg->auth.n_allow, cfg->auth.n_allow == 1 ? "" : "s",
             cfg->auth.require_pki ? "required" : "optional",
             (unsigned)cfg->auth.window_s);
    for (int i = 0; i < cfg->auth.n_allow; i++)
    {
        if (!cfg->auth.allow[i].key_set)
        {
            /* PKI then proves only "the key the node stored for that number",
             * which it learned from a NodeInfo, possibly a forged one */
            ESP_LOGW(TAG, "allow '%s' has no pinned key: pin it (GET /api/mesh "
                     "recent[].key)", cfg->auth.allow[i].name);
        }
    }
    if (usb_acm_cli_gps_enabled())
    {
        ESP_LOGI(TAG, "the USB GPS (NMEA) reader is paused while mesh_link "
                 "owns the port");
    }
    if (!usb_acm_cli_gps_enabled() && !usb_acm_cli_console_enabled())
    {
        ESP_LOGW(TAG, "usb_acm_cli gps and console are both off: the port "
                 "is not read, no node session");
    }
    return ESP_OK;
}

esp_err_t mesh_link_stop(void)
{
    if (s_started)
    {
        s_started = false;
        (void)usb_acm_cli_untap(s_rxq);
        /* the task notices within one 100 ms receive; never reuse its
         * static stack/TCB while it still runs */
        for (int i = 0; i < 20 && s_task != NULL; i++)
        {
            vTaskDelay(pdMS_TO_TICKS(50));
        }
    }
    s_state = ST_OFF;
    return (s_task == NULL) ? ESP_OK : ESP_ERR_TIMEOUT;
}
