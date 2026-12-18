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
 * @file mesh_link.h
 * @brief A stock Meshtastic node on the USB port as the device's mesh radio
 *        (research, 2026-12-09; not upstream).
 *
 * mesh_link speaks the node's protobuf stream API over usb_acm_cli's serial
 * claim (owner "mesh_link"), authenticates text DMs (allow-list, PKI, pinned key, time window,
 * replay; mesh_link_auth.h) and hands accepted commands to the rule engine
 * as `mesh.cmd` events. Rules decide what a command does (`script.run`,
 * ...) and answer with the `mesh.send` action. Nothing car-specific here.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/** Settings, the event source/action and the HTTP routes. AFTER
 *  event_manager_init (it declares a source) and usb_acm_cli_init. */
esp_err_t mesh_link_init(void);

/** The task, when enabled. AFTER usb_acm_cli_start. */
esp_err_t mesh_link_start(void);

esp_err_t mesh_link_stop(void);

/** true while a node session is ready; @p node gets "!2c3d4e5f" (cap >= 10)
 *  whenever the node number is known. For the USB status line. */
bool mesh_link_session(char *node, size_t cap);

/** Send a text DM. @p to: "!hex", decimal, an allow-list name, or "last"
 *  (the sender of the last accepted command). The text is cut to 200 bytes
 *  on a UTF-8 boundary. ESP_ERR_INVALID_STATE: no node session. */
esp_err_t mesh_link_send(const char *to, const char *text, bool want_ack,
                         uint32_t *id_out);

#ifdef __cplusplus
}
#endif
