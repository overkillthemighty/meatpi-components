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
 * @file addon_update_cli.c
 * @brief The `addonupd` console command (2026-12-30): bare or `status` = the
 *        summary, `check` = ask for a check of the list now, `install <id>
 *        [version] [--allow perm,...] [--downgrade] [--restart]` = the same
 *        request the route takes, `abort` = stop the install job. Registered
 *        from the settings on_apply behind `cli` (standard 6b).
 */
#include "addon_update_private.h"

#include <stdio.h>
#include <string.h>

#include "argtable3/argtable3.h"
#include "esp_attr.h"

#include "cmdline_manager.h"

static struct
{
    struct arg_str *action;
    struct arg_str *id;
    struct arg_str *version;
    struct arg_str *allow;
    struct arg_lit *downgrade;
    struct arg_lit *restart;
    struct arg_end *end;
} s_args;

static void print_item(const addon_update_item_t *it)
{
    cmdline_printf("  %s %s", it->id, it->installed);

    if (it->pending[0] != '\0')
    {
        cmdline_printf(" (%s after a restart)", it->pending);
    }

    if (it->available)
    {
        cmdline_printf(": update to %s", it->latest_version);

        if (it->added_count > 0)
        {
            cmdline_printf(", asks for %s more", it->added_permissions);
        }
    }
    else if (strcmp(it->reason, "needs_firmware") == 0)
    {
        cmdline_printf(": %s needs firmware %s", it->latest_version, it->needs_fw);
    }
    else
    {
        cmdline_printf(": %s", it->reason[0] ? it->reason : "no update");
    }

    if (it->installed_yanked)
    {
        cmdline_printf("  THIS VERSION WAS WITHDRAWN: %s", it->yank_reason);
    }

    cmdline_printf("\n");
}

static void print_job(const addon_update_status_t *st)
{
    if (!st->job_active && st->job_state == ADDON_UPDATE_JOB_IDLE)
    {
        return;
    }

    cmdline_printf("job %lu: %s %s %s", (unsigned long)st->job_id,
                   adu_job_state_str(st->job_state), st->job_addon, st->job_version);

    if (st->job_total > 0)
    {
        cmdline_printf(" %lu/%lu bytes (try %u)", (unsigned long)st->job_received,
                       (unsigned long)st->job_total, (unsigned)st->job_attempt);
    }

    if (st->job_error[0] != '\0')
    {
        cmdline_printf("  %s%s%s", st->job_error, st->job_detail[0] ? ": " : "",
                       st->job_detail);
    }

    if (st->job_restart_needed)
    {
        cmdline_printf("  (restart to start it)");
    }

    cmdline_printf("\n");
}

static void print_summary(void)
{
    static addon_update_status_t st EXT_RAM_BSS_ATTR; /* 10 KB: off the stack */

    if (addon_update_status(&st) != ESP_OK)
    {
        cmdline_printf("addonupd: not running\n");
        return;
    }

    cmdline_printf("channel: %s (%s)  scheduled check: %s  downloads: WiFi only\n",
                   st.channel, st.channel_from, st.enabled ? "on" : "off");

    if (st.next_in_s >= 0)
    {
        cmdline_printf("next check in %ld s\n", (long)st.next_in_s);
    }

    cmdline_printf("uplink: %s%s\n", st.uplink, st.is_cellular ? " (mobile)" : "");
    cmdline_printf("list: %s %s\n", st.list_state,
                   st.list_url[0] ? st.list_url : "(no address yet)");

    if (!st.checked)
    {
        cmdline_printf("last check: none yet\n");
    }
    else
    {
        cmdline_printf("last check: %s %lu s ago%s%s%s\n", st.check_ok ? "ok" : "FAILED",
                       (unsigned long)st.check_age_s, st.etag_hit ? " (unchanged)" : "",
                       st.check_error[0] ? " " : "", st.check_error);
    }

    cmdline_printf("%u add-on(s) installed, %u with an update\n",
                   (unsigned)st.n_installed, (unsigned)st.updates_available);

    for (size_t i = 0; i < st.n_installed; i++)
    {
        print_item(&st.installed[i]);
    }

    print_job(&st);
}

static int cmd_install(void)
{
    addon_update_install_t r;
    char why[ADDON_UPDATE_CODE_LEN] = "";
    char allow[ADU_CONFIRM_LEN] = "";
    uint32_t flags = (s_args.restart->count > 0 ? ADDON_UPDATE_FLAG_RESTART : 0U) |
                     (s_args.downgrade->count > 0 ? ADDON_UPDATE_FLAG_DOWNGRADE : 0U);
    adu_version_t v;

    if (s_args.id->count == 0 || !adu_id_valid(s_args.id->sval[0]))
    {
        cmdline_printf("%s\nERROR\n", adu_arg_text(ADU_ARG_ID));
        return 1;
    }

    if (s_args.version->count > 0 && !adu_version_parse(s_args.version->sval[0], &v))
    {
        cmdline_printf("%s\nERROR\n", adu_arg_text(ADU_ARG_VERSION));
        return 1;
    }

    if (s_args.allow->count > 0)
    {
        snprintf(allow, sizeof(allow), "%s", s_args.allow->sval[0]);
    }

    esp_err_t err = addon_update_install(
        s_args.id->sval[0], (s_args.version->count > 0) ? s_args.version->sval[0] : NULL,
        allow, flags, &r, why);

    if (err == ESP_ERR_NOT_ALLOWED)
    {
        cmdline_printf("refused (%s): %s\n", why, adu_code_text(why));

        if (strcmp(why, "needs_confirm_permissions") == 0)
        {
            cmdline_printf("it adds: %s  (repeat with --allow %s)\n", r.added, r.added);
        }
        else if (r.needs_fw[0] != '\0')
        {
            cmdline_printf("it needs firmware %s\n", r.needs_fw);
        }

        cmdline_printf("ERROR\n");
        return 1;
    }

    if (err != ESP_OK)
    {
        cmdline_printf("install: %s\nERROR\n", esp_err_to_name(err));
        return 1;
    }

    if (r.already)
    {
        cmdline_printf("%s %s is already installed\nOK\n", r.addon, r.version);
        return 0;
    }

    cmdline_printf("job %lu: %s %s -> %s%s (follow it with `addonupd`)\nOK\n",
                   (unsigned long)r.job_id, r.addon, r.from, r.version,
                   r.same_job ? " (already running)" : "");
    return 0;
}

static int cmd_abort(void)
{
    char why[ADDON_UPDATE_CODE_LEN] = "";
    uint32_t id = 0;
    esp_err_t err = addon_update_abort(&id, why);

    if (err != ESP_OK)
    {
        cmdline_printf("abort refused (%s): %s\nERROR\n", why, adu_code_text(why));
        return 1;
    }

    cmdline_printf("job %lu is being stopped\nOK\n", (unsigned long)id);
    return 0;
}

static int cmd_addonupd(int argc, char **argv)
{
    int errors = arg_parse(argc, argv, (void **)&s_args);

    if (errors != 0)
    {
        arg_print_errors(stdout, s_args.end, argv[0]);
        return 1;
    }

    const char *action = (s_args.action->count > 0) ? s_args.action->sval[0] : "status";

    if (strcmp(action, "status") == 0)
    {
        print_summary();
        cmdline_printf("OK\n");
        return 0;
    }

    if (strcmp(action, "check") == 0)
    {
        uint32_t id = 0;
        char why[ADDON_UPDATE_CODE_LEN] = "";
        esp_err_t err = addon_update_check_now(&id, why);

        cmdline_printf("check: %s%s%s (job %lu)\n", esp_err_to_name(err),
                       why[0] ? " " : "", why, (unsigned long)id);
        cmdline_printf(err == ESP_OK ? "OK\n" : "ERROR\n");
        return err == ESP_OK ? 0 : 1;
    }

    if (strcmp(action, "install") == 0)
    {
        return cmd_install();
    }

    if (strcmp(action, "abort") == 0)
    {
        return cmd_abort();
    }

    cmdline_printf("addonupd: unknown action '%s'\n", action);
    return 1;
}

esp_err_t addon_update_register_cli(void)
{
    s_args.action = arg_str0(NULL, NULL, "<status|check|install|abort>", "bare = status");
    s_args.id = arg_str0(NULL, NULL, "<id>", "install: the installed add-on");
    s_args.version = arg_str0(NULL, NULL, "[version]",
                              "install: a named version (default: the offered one)");
    s_args.allow = arg_str0(NULL, "allow", "<perm,...>",
                            "install: the permissions it adds, confirmed");
    s_args.downgrade = arg_lit0(NULL, "downgrade", "install: an older named version");
    s_args.restart = arg_lit0(NULL, "restart", "install: restart 1.5 s after it installed");
    s_args.end = arg_end(8);

    static const esp_console_cmd_t CMD =
    {
        .command = "addonupd",
        .help = "Add-on updates from the release list: status; check; "
                "install <id> [version] [--allow perms] [--downgrade] [--restart]; abort",
        .hint = NULL,
        .func = cmd_addonupd,
        .argtable = &s_args,
    };

    return cmdline_manager_register(&CMD);
}
