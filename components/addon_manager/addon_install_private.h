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
 * @file addon_install_private.h
 * @brief Internal (2026-12-30): the install flow of addon_install.c as the
 *        steps its two sources call. The HTTP route (addon_install_http.c)
 *        feeds the request body, addon_manager_install_buffer()
 *        (addon_install_buffer.c) feeds a buffer; the staging, the checks,
 *        the swap and the audit record are the same code.
 */
#pragma once

#include "addon_manager.h"
#include "addon_uninstall.h"

/** One install at work (PSRAM, from addon_inst_open to addon_inst_close). */
typedef struct addon_inst addon_inst_t;

/** Only one install runs: true when the caller now holds the right (an
 *  uninstall or disable at work is addon_manager_busy(), asked apart). */
bool addon_install_claim(void);
void addon_install_release(void);

/** Clear what an earlier failure left and open .inst. NULL: refused, with
 *  the HTTP status in @p status and the sentence in @p why. @p o must stay
 *  valid until addon_inst_close(). */
addon_inst_t *addon_inst_open(const addon_install_opts_t *o, int *status,
                              const char **why);

/** The next bytes of the package (any split). NULL, or a refusal's sentence;
 *  addon_inst_status() says its HTTP code. */
const char *addon_inst_feed(addon_inst_t *in, const uint8_t *data, size_t n);

/** The package is whole: the end and the main file are checked. NULL or a
 *  refusal's sentence. */
const char *addon_inst_finish(addon_inst_t *in);

/** The HTTP status of the last refusal (400 unless a step said more). */
int addon_inst_status(const addon_inst_t *in);

/** The package is staged: swap it in, write the audit record, fill @p r.
 *  ESP_OK, or ESP_FAIL with r->status and r->error. */
esp_err_t addon_inst_commit(addon_inst_t *in, addon_install_result_t *r);

/** Remove what is staged and free @p in (NULL is fine). */
void addon_inst_close(addon_inst_t *in);

/** @p r as a refusal; returns ESP_FAIL. */
esp_err_t addon_inst_refused(addon_install_result_t *r, int status,
                             const char *sentence);
