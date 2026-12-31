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
 * @file ha_webhooks_status.c
 * @brief The `status` section of the push body (moved out of
 *        ha_webhooks_payload.c, 2026-12-24, to keep that file under 700
 *        lines): device_id and versions, the network and battery keys, the
 *        sleep keys, the firmware update keys (the composition root's
 *        provider). Built from RAM getters only.
 */
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "cJSON.h"

#include "autopid.h"
#include "battery_monitor.h"
#include "dev_status_manager.h"
#include "ha_webhooks.h" /* ha_webhooks_fw_provider_t (2026-10-18) */
#include "mdns_manager.h"
#include "obd_chip.h"
#include "sdkconfig.h"
#include "sleep_manager.h" /* status.sleep_mode (2026-11-15) */
#include "vpn_manager.h"
#include "wifi_manager.h" /* wifi_manager_get_sta_ip: status.sta_ip */

#include "ha_webhooks_private.h"

/* the firmware update keys' provider (the composition root's, 2026-10-18) */
static ha_webhooks_fw_provider_t s_fw_provider;
/* the add-on update keys' provider (2026-12-30) */
static ha_webhooks_addon_provider_t s_addon_provider;

esp_err_t ha_webhooks_set_addon_provider(ha_webhooks_addon_provider_t fn)
{
    s_addon_provider = fn;
    return ESP_OK;
}

esp_err_t ha_webhooks_set_fw_provider(ha_webhooks_fw_provider_t fn)
{
    s_fw_provider = fn;
    return ESP_OK;
}

/* ---- status section (mirror of /api/status + device_id) ------------------- */

/** What the device is about to do about sleep (2026-12-01, Ali: Home
 *  Assistant should know that the device is going to sleep). Always the
 *  same five keys, so a diff push says when one goes back to its rest value:
 *  `sleep_state` is `awake`, or `sleeping` once the entry sequence has begun
 *  (the last push before the radios stop: ha_webhooks_flush()); `sleep_cause`
 *  is what will put it to sleep or is doing so (`none`, `delay`, `critical`,
 *  `request`, `guard`, `test`); `sleep_in_s` the seconds to that entry (0
 *  with none); `keep_awake_s` what is left of a client's keep-awake lease;
 *  `wake_after_s` the wake time of a sleep that was asked for (0: none);
 *  `short_wake`, `battery_low`, `battery_low_last_v`,
 *  `battery_low_last_time`, `battery_protect`, `battery_protect_v` and
 *  `battery_protect_time`: the battery alerts (2026-12-10). */
static void status_sleep_keys(cJSON *s, const sleep_manager_status_t *sleep)
{
    bool entering = sleep->entering != NULL && sleep->entering[0] != '\0';
    const char *cause = "none";

    if (entering)
    {
        cause = sleep->entering;
    }
    else if (sleep->pending == SLEEP_MANAGER_PENDING_DELAY)
    {
        cause = "delay";
    }
    else if (sleep->pending == SLEEP_MANAGER_PENDING_CRITICAL)
    {
        cause = "critical";
    }
    else if (sleep->pending == SLEEP_MANAGER_PENDING_REQUEST)
    {
        cause = "request";
    }

    cJSON_AddStringToObject(s, "sleep_state", entering ? "sleeping" : "awake");
    cJSON_AddStringToObject(s, "sleep_cause", cause);
    cJSON_AddNumberToObject(s, "sleep_in_s", (double)sleep->sleep_in_s);
    cJSON_AddNumberToObject(s, "keep_awake_s", (double)sleep->keep_awake_s);
    cJSON_AddNumberToObject(s, "wake_after_s", (double)sleep->wake_after_s);
    /* 2026-12-10: the unit is awake only to send (it sleeps again within
       seconds), the low-battery warning stands, the reading and the time
       of the last warning (a warning that is told late, with the battery
       back, shows as a time that is new), the battery protection acted and
       the battery has not been back since, with the reading and the time
       of that (epoch s, 0: never or the clock was not set) */
    cJSON_AddBoolToObject(s, "short_wake", sleep->short_wake);
    cJSON_AddBoolToObject(s, "battery_low", sleep->battery_low);
    cJSON_AddNumberToObject(s, "battery_low_last_v",
                            (double)((int)(sleep->low_last_v * 100.0f + 0.5f))
                                / 100.0);
    cJSON_AddNumberToObject(s, "battery_low_last_time",
                            (double)sleep->low_last_time);
    cJSON_AddBoolToObject(s, "battery_protect", sleep->protect);
    cJSON_AddNumberToObject(s, "battery_protect_v",
                            (double)((int)(sleep->protect_v * 100.0f + 0.5f))
                                / 100.0);
    cJSON_AddNumberToObject(s, "battery_protect_time",
                            (double)sleep->protect_time);
}

/** The four keys of the device catalog's diagnostic sensors (2026-11-15).
 *  The integration's catalog gives every WiCAN the sensors Sleep mode, CAN
 *  protocol, ECU PID count and AutoPID loop, read from `sleep_mode`,
 *  `can_protocol`, `ecu_pids_num` and `loop_status`. No firmware ever sent
 *  them (not this one, not the 4.x line): four sensors with no value on
 *  every device, seen on a first-time setup with Home Assistant 2026.11.1.
 *  All four are RAM reads (the poster's stack is in PSRAM). */
static void status_catalog_keys(cJSON *s)
{
    sleep_manager_status_t sleep;

    /* Power Saving as it is set: the device that sleeps does not push */
    if (sleep_manager_status(&sleep) == ESP_OK)
    {
        cJSON_AddStringToObject(s, "sleep_mode", sleep.enabled ? "on" : "off");
        status_sleep_keys(s, &sleep);
    }

    /* the vehicle protocol in effect, in words: the pinned one, else the
       current car's; with neither the chip's own search picks */
    char proto[48];

    if (autopid_protocol_text(proto, sizeof(proto)) == 0)
    {
        snprintf(proto, sizeof(proto), "Automatic");
    }

    cJSON_AddStringToObject(s, "can_protocol", proto);

    autopid_stats_t ap;

    if (autopid_stats(&ap) == ESP_OK)
    {
        bool paused = ap.paused_voltage || ap.paused_client ||
                      ap.paused_diag || ap.paused_bus;

        cJSON_AddNumberToObject(s, "ecu_pids_num", (double)ap.pids_loaded);
        cJSON_AddStringToObject(s, "loop_status",
                                ap.running ? "Running"
                                : paused   ? "Paused"
                                           : "Stopped");
    }
}

cJSON *hw_status_build(void)
{
    cJSON *s = cJSON_CreateObject();

    if (s == NULL)
    {
        return NULL;
    }

    /* device_id: the HA integration binds/validates on this (coordinator
       _validate_device_identity), REQUIRED */
    cJSON_AddStringToObject(s, "device_id",
                            dev_status_manager_device_id());

    /* identity for the device registry, device-type inference and the
       update entity (contract v2 guarantees these in every push: the
       build_payload overlay keeps them alive through diff mode) */
    cJSON_AddStringToObject(s, "fw_version",
                            dev_status_manager_app_version());
    cJSON_AddStringToObject(s, "hw_version", CONFIG_WICAN_HW_VERSION);
    cJSON_AddStringToObject(s, "device_type", CONFIG_WICAN_DEVICE_TYPE);

    /* the revision of the webhook settings in use (2026-11-14): Home
       Assistant compares it with the one it wants and hands its settings
       over in the reply to this push while they differ. "" = none. The key
       says "this firmware reads replies", so it is left out while the user
       pinned the webhook here (manual_override): nothing is taken from a
       reply then, as nothing is taken from a registration. */
    char rev[HW_REV_LEN];

    if (hw_rev_live(rev))
    {
        cJSON_AddStringToObject(s, "webhook_rev", rev);
    }

    /* the manifest updater's word (2026-10-18): the integration's update
       entity reads these instead of the GitHub release list */
    if (s_fw_provider != NULL)
    {
        bool available = false;
        char latest[32] = "";

        if (s_fw_provider(&available, latest, sizeof(latest)))
        {
            cJSON_AddBoolToObject(s, "fw_update_available", available);
            cJSON_AddStringToObject(s, "fw_latest_version", latest);
            cJSON_AddStringToObject(s, "fw_build",
                                    dev_status_manager_app_build());
        }
    }

    /* the add-on updater's word (2026-12-30): installed add-ons with an
       update to install; RAM only, we are on the poster task */
    hw_status_addon_keys(s, s_addon_provider);

    const char *host = mdns_manager_hostname();

    if (host != NULL && host[0] != '\0')
    {
        char url[48];

        snprintf(url, sizeof(url), "http://%s", host);
        cJSON_AddStringToObject(s, "mdns", url); /* HA configuration_url */
    }

    cJSON *bits = cJSON_AddObjectToObject(s, "bits");

    for (int i = 0; i < 24; i++)
    {
        EventBits_t bit = (EventBits_t)1u << i;
        const char *name = dev_status_manager_bit_name(bit);

        if (strcmp(name, "unknown") != 0)
        {
            cJSON_AddBoolToObject(bits, name,
                                  dev_status_manager_is_set(bit));
        }
    }

    cJSON_AddBoolToObject(s, "network_connected",
                          dev_status_manager_any_set(
                              DEV_STATUS_NETWORK_CONNECTED_MASK));

    char uptime[HW_TS_LEN] = "";

    dev_status_manager_format_uptime(uptime, sizeof(uptime));
    cJSON_AddStringToObject(s, "uptime", uptime);
    cJSON_AddStringToObject(s, "version",
                            dev_status_manager_app_version());

    float temp_c = 0;

    if (dev_status_manager_temperature(&temp_c) == ESP_OK)
    {
        cJSON_AddNumberToObject(s, "temp_c",
                                (double)((int)(temp_c * 10)) / 10.0);
    }

    /* the integration's fixed sensor entities (attributes.py) */
    bool sta = dev_status_manager_is_set(DEV_STATUS_BIT_STA_ENABLED);
    bool ap = dev_status_manager_is_set(DEV_STATUS_BIT_AP_ENABLED);

    cJSON_AddStringToObject(s, "wifi_mode",
                            (sta && ap) ? "AP+Station"
                            : sta       ? "Station"
                            : ap        ? "AP"
                                        : "Off");

    /* the station's IPv4 (issue #977): the integration's `sta_ip`
       diagnostic sensor and the device card's configuration_url read it
       from the push. The legacy /check_status carried it for the polling
       integration; no webhook ever did, so on a push-based install the
       sensor stayed empty. Present while the station holds an address,
       omitted otherwise: in `changed` mode HA keeps the last one until
       the station joins again, and a new address is a change that goes
       out at once. */
    char sta_ip[16] = "";

    if (wifi_manager_get_sta_ip(sta_ip, sizeof(sta_ip)) == ESP_OK &&
        sta_ip[0] != '\0')
    {
        cJSON_AddStringToObject(s, "sta_ip", sta_ip);
    }

    cJSON_AddStringToObject(
        s, "ble_status",
        dev_status_manager_is_set(DEV_STATUS_BIT_BLE_ENABLED)
            ? "enable" : "disable");

    float volts = 0;

    if (battery_monitor_voltage(&volts) == ESP_OK)
    {
        cJSON_AddNumberToObject(s, "batt_voltage",
                                (double)((int)(volts * 100)) / 100.0);
    }

    /* device-contract v2 ECU/chip health (the last missing status keys):
       ecu_status = is the VEHICLE answering polls; obd_chip_status = the
       MIC3624's READY pin. */
    cJSON_AddStringToObject(s, "ecu_status",
                            autopid_ecu_online() ? "online" : "offline");
    cJSON_AddStringToObject(s, "obd_chip_status",
                            obd_chip_status_ok() ? "ready" : "offline");

    status_catalog_keys(s);

    /* vpn_ip is HA's away-from-home control endpoint (it registers the
       tunnel address as the backup for /api/webhook + buttons).
       vpn_status takes vpn_manager's own words (issue #985: a 4-entry
       table here read past its end once PAUSED joined the enum, so
       `connected` pushed garbage and `paused` read "connecting"). */
    vpn_manager_status_t vs;

    if (vpn_manager_status(&vs) == ESP_OK)
    {
        cJSON_AddStringToObject(s, "vpn_status",
                                vpn_manager_state_str(vs.state));

        char tip[32];

        if (vpn_manager_tunnel_ip(tip, sizeof(tip)) == ESP_OK)
        {
            cJSON_AddStringToObject(s, "vpn_ip", tip);
        }
    }

    return s;
}
