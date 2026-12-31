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
 * @file addon_install_buffer.c
 * @brief addon_manager_install_buffer() (2026-12-30, add-on update checker,
 *        phase 0): the install flow of addon_install.c fed from a package
 *        that is already in memory (a download, a test), not from an HTTP
 *        body. Same checks, same refusals, same swap, same security-log
 *        record; the actor is the caller's.
 */
#include "addon_install_private.h"
#include "addon_disable.h"
#include "addon_wca.h"

#include <stdio.h>
#include <string.h>

#include "esp_log.h"

#define CHUNK  1024             /* what the HTTP route reads at a time     */

static const char *TAG = "addon_manager";

size_t addon_manager_package_max(void)
{
    return ADDON_WCA_MAX;
}

static esp_err_t from_buffer(const uint8_t *pkg, size_t len,
                             const addon_install_opts_t *o,
                             addon_install_result_t *r)
{
    int status;
    const char *bad;
    addon_inst_t *in = addon_inst_open(o, &status, &bad);

    if (in == NULL)
    {
        return addon_inst_refused(r, status, bad);
    }

    for (size_t at = 0; at < len && bad == NULL; at += CHUNK)
    {
        size_t n = (len - at < CHUNK) ? len - at : CHUNK;

        bad = addon_inst_feed(in, pkg + at, n);
    }

    if (bad == NULL)
    {
        bad = addon_inst_finish(in);
    }

    esp_err_t err = (bad != NULL)
                    ? addon_inst_refused(r, addon_inst_status(in), bad)
                    : addon_inst_commit(in, r);

    addon_inst_close(in);
    return err;
}

bool addon_manager_install_busy(void)
{
    return addon_install_busy();
}

esp_err_t addon_manager_install_buffer(const uint8_t *pkg, size_t len,
                                       const addon_install_opts_t *o,
                                       addon_install_result_t *r)
{
    char text[ADDON_WCA_MSG_LEN];

    if (pkg == NULL || r == NULL)
    {
        return ESP_ERR_INVALID_ARG;
    }

    memset(r, 0, sizeof(*r));

    if (len == 0)
    {
        (void)addon_wca_text(ADDON_WCA_E_ARCHIVE, NULL, NULL, text, sizeof(text));
        return addon_inst_refused(r, 400, text);
    }

    if (len > ADDON_WCA_MAX)
    {
        snprintf(text, sizeof(text), ADDON_WCA_FMT_BIG,
                 (unsigned)(ADDON_WCA_MAX / 1024));
        return addon_inst_refused(r, 413, text);
    }

    /* an uninstall or a disable at work could be under the folders */
    if (addon_manager_busy())
    {
        return addon_inst_refused(r, 409, ADDON_ERR_BUSY);
    }

    if (!addon_install_claim())
    {
        return addon_inst_refused(r, 409, ADDON_WCA_ERR_BUSY);
    }

    esp_err_t err = from_buffer(pkg, len, o, r);

    addon_install_release();

    if (err != ESP_OK)
    {
        ESP_LOGW(TAG, "install refused: %s", r->error);
    }

    return err;
}
