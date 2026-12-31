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
 * @file addon_manager.h
 * @brief The runtime add-on engine: Berry add-ons installed in
 *        /data/addons/<id>/, each in its own VM, on one task, within a
 *        PSRAM cap and a CPU budget of its own.
 *
 * An add-on is a folder /data/addons/<id>/ with a manifest.json and a
 * Berry file (main.be unless the manifest names another). At boot the
 * engine reads every manifest, then starts every add-on it accepts on its
 * one `addon_run` task: a VM per add-on, its main file run once, then its
 * timers' callbacks one at a time. An add-on that raises an error, runs
 * past its time, takes more than its PSRAM or more than its share of the
 * CPU is stopped and its VM deleted; it starts again 10 s later, and the
 * third crash within 10 minutes disables it until the next boot. A user can
 * disable an add-on for good (POST /api/addons/<id>/disable), and the
 * engine does it itself after `auto_disable_crashes` crashes in a row
 * (2026-12-24); the flag is a file in the add-on's folder.
 *
 * The engine joins the boot through ext_manager (WICAN_EXTENSION): its
 * init runs in ext_manager_init_late (after every component's init), its
 * start in ext_manager_start_late, its stop in ext_manager_stop. main
 * calls nothing of it. Without a /data/addons folder it creates no task
 * and takes no memory beyond its static state.
 */
#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ADDON_MAX          8    /* add-ons the engine runs at most       */
#define ADDON_ID_LEN       16   /* 15 characters + NUL                    */
#define ADDON_VERSION_LEN  16
#define ADDON_DETAIL_LEN   96   /* 64 until 2026-12-30: the ble.connect refusals are 72 */
/* the task add-on code runs on: recovery mode (restart_tracker) is asked
   by it, and the composition root asks first (2026-12-18) */
#define ADDON_MANAGER_TASK_NAME "addon_run"

typedef enum
{
    ADDON_CPU_LOW = 0,          /* 50 ms a callback, 5 % of 10 s          */
    ADDON_CPU_NORMAL,           /* 200 ms a callback, 20 % of 10 s        */
} addon_cpu_class_t;

typedef enum
{
    ADDON_STATE_INVALID = 0,    /* its manifest or file was refused       */
    ADDON_STATE_LOADED,         /* accepted, not started yet              */
    ADDON_STATE_RUNNING,
    ADDON_STATE_STOPPED,        /* stopped on purpose (sleep)             */
    ADDON_STATE_CRASHED,        /* stopped by the engine; starts again    */
    ADDON_STATE_DISABLED,       /* off: by the user or after crashes (2026-12-24) */
    ADDON_STATE_SKIPPED,        /* not started: recovery mode holds them  */
    ADDON_STATE_REMOVED,        /* uninstalled (2026-12-18): its slot is free after a restart */
    ADDON_STATE_ENABLED,        /* (2026-12-24) enabled again: it starts after a restart */
} addon_state_t;

/** Who turned a disabled add-on off (GET /api/addons `disabled_by`). */
typedef enum
{
    ADDON_OFF_NONE = 0,
    ADDON_OFF_USER,             /* POST /api/addons/<id>/disable             */
    ADDON_OFF_CRASHES,          /* the engine, after repeated crashes         */
    ADDON_OFF_RESTART,          /* stopped until the next boot (the old limit,
                                   only with auto_disable_crashes 0)      */
} addon_off_by_t;

typedef enum
{
    ADDON_REASON_NONE = 0,
    ADDON_REASON_MANIFEST,      /* manifest.json refused                  */
    ADDON_REASON_LOAD,          /* the main file missing or too big       */
    ADDON_REASON_EXCEPTION,     /* an error the add-on did not catch      */
    ADDON_REASON_TIMEOUT,       /* a callback ran past its time           */
    ADDON_REASON_CPU,           /* over its share of the CPU              */
    ADDON_REASON_OOM,           /* over its PSRAM cap, or no PSRAM free   */
    ADDON_REASON_SLEEP,         /* the device went to sleep               */
    ADDON_REASON_RECOVERY,      /* recovery mode (restart_tracker)        */
    ADDON_REASON_NO_PSRAM,      /* 2026-12-30: the system was short of PSRAM
                                   at the start; not a crash, not counted  */
} addon_reason_t;

/* What an add-on's manifest grants it (`permissions`). Default deny: a
 * binding that needs one of these does not exist in a VM without it. */
#define ADDON_PERM_SERIAL       (1u << 0) /* `serial` or `serial:VID:PID`  */
#define ADDON_PERM_VALUES_READ  (1u << 1) /* value(), value_age()          */
#define ADDON_PERM_EVENTS_READ  (1u << 2) /* reserved: no binding yet      */
#define ADDON_PERM_STORE        (1u << 3) /* store                         */
#define ADDON_PERM_SECRETS      (1u << 4) /* reserved: no binding yet      */
#define ADDON_PERM_LOGGER       (1u << 5) /* logger.write (2026-12-18)     */
#define ADDON_PERM_SD           (1u << 6) /* sd: its folder on the card    */
#define ADDON_PERM_BLE_STATE    (1u << 7) /* `ble.state`: the link state (2026-12-28) */
#define ADDON_PERM_BLE_SCAN     (1u << 8) /* `ble.scan`: one passive scan; it
                                             includes ble.state            */
#define ADDON_PERM_PUBLISH      (1u << 9) /* publish() (2026-12-29; 7, 8: ble) */
#define ADDON_PERM_BLE_CONNECT  (1u << 10) /* `ble.connect`: connect to a device,
                                              GATT read, write, subscribe; it
                                              includes ble.state (2026-12-30) */
#define ADDON_PERM_USB_INFO     (1u << 11) /* `usb.info`: the `usb` module, usb.devices():
                                              what is attached to the USB port, read only
                                              (2026-12-31)                  */
#define ADDON_PERM_BLE_PICKED   (1u << 12) /* `ble.connect:picked`: connect only to the
                                              devices picked in its own ble_device
                                              settings (2026-12-31)         */
#define ADDON_SERIAL_IDS_MAX    4         /* `serial:VID:PID` names        */

typedef struct
{
    uint16_t bits;                        /* ADDON_PERM_*                  */
    bool     serial_any;                  /* `serial`: any device          */
    uint8_t  n_serial;                    /* `serial:VID:PID` names        */
    uint16_t vid[ADDON_SERIAL_IDS_MAX];
    uint16_t pid[ADDON_SERIAL_IDS_MAX];
} addon_perms_t;

/** One add-on as GET /api/addons shows it. */
typedef struct
{
    char              id[ADDON_ID_LEN];
    char              version[ADDON_VERSION_LEN];
    char              name[32];         /* the manifest's name, else the id
                                           (2026-12-30)                     */
    addon_state_t     state;
    addon_reason_t    reason;
    char              detail[ADDON_DETAIL_LEN];
    addon_off_by_t    disabled_by;      /* when state is disabled        */
    uint8_t           crashes_in_a_row; /* when disabled_by is crashes   */
    bool              flag_saved;       /* its disabled flag file is written */
    bool              restartable;      /* POST .../restart would restart it (2026-12-29) */
    uint32_t          psram_used;       /* bytes                          */
    uint32_t          psram_peak;
    uint32_t          psram_cap;
    addon_cpu_class_t cpu;
    uint16_t          cpu_permille;     /* duty over the last 10 s        */
    uint16_t          crashes;          /* since boot                     */
    uint32_t          emits_dropped;    /* events over its rate, since boot */
    uint32_t          actions_dropped;  /* rule actions or script action()
                                           calls that did not reach it: no handler, a full queue, or
                                           its run ended while the action
                                           waited; since boot. One that
                                           arrives while it does not run is
                                           refused, not counted            */
    uint32_t          uptime_s;         /* since its last start           */
    uint32_t          audits_dropped;   /* audit() over its rate, since boot */
    uint32_t          serial_errors;    /* exceptions in serial callbacks    */
    uint32_t          logger_dropped;   /* logger.write() refused, since boot */
    bool              ble_scanning;     /* its passive scan runs (2026-12-28) */
    uint32_t          ble_reports;      /* reports given to it, last scan  */
    uint32_t          ble_dropped;      /* held reports lost: the table full */
    uint32_t          ble_errors;       /* exceptions in its ble callbacks   */
    uint8_t           ble_conn;         /* addon_ble_conn_t: its manifest's
                                           connect mode (2026-12-30)         */
    bool              ble_connected;    /* a Bluetooth link is open          */
    uint32_t          ble_connects;     /* links that came up, last start    */
    uint32_t          ble_connect_fails;/* connects that failed              */
    uint32_t          ble_notifies_dropped; /* replaced or cut off in its queue */
    bool              ble_scans;        /* counts as a Bluetooth scanner: its
                                           manifest's ble.scan, else any ble.*
                                           permission (2026-12-28)          */
    addon_perms_t     perms;            /* what its manifest grants       */
    char              installed_version_pending[ADDON_VERSION_LEN];
                                        /* 2026-12-30: the version of a package
                                           installed this boot that waits for a
                                           restart (its folder was replaced; the
                                           slot runs the old files); "" if none */
} addon_info_t;

/** Log descriptor, the addon.stopped source, GET /api/addons; reads
 *  /data/addons and registers what each accepted add-on's manifest offers
 *  (statuses, events, actions, values, settings: all of an add-on or
 *  none). Before the settings apply pass. Idempotent. */
esp_err_t addon_manager_init(void);

/** Start the add-ons on the addon_run task. */
esp_err_t addon_manager_start(void);

/** Stop every add-on (sleep): their VMs are deleted. Waits 3 s at most. */
esp_err_t addon_manager_stop(void);

/** Where `logger.write(name, number)` goes (2026-12-18): one number into the
 *  data logger's params stream as source @p source (the add-on's id), name
 *  @p name. The composition root wires it (main_glue_logger.c), so this
 *  component does not depend on the logger. NULL (the default): the
 *  permission's writes answer false with reason `no_logger`. Called on the
 *  addon_run task, must not block. */
typedef esp_err_t (*addon_logger_sink_fn)(const char *source,
                                          const char *name, double value);
void addon_manager_set_logger_sink(addon_logger_sink_fn fn);

/** A copy of up to @p max add-ons' state. @return how many. Any task. */
size_t addon_manager_list(addon_info_t *out, size_t max);

/* ---- install from a buffer (2026-12-30, add-on update checker, phase 0) --- */

/** What an install from a buffer must find in the package. */
typedef struct
{
    const char          *want_id;       /* NULL: no check                     */
    const char          *want_version;  /* NULL: no check                     */
    const addon_perms_t *want_perms;    /* NULL: no check                     */
    const char          *who;           /* the security log's actor ("" when
                                           NULL), e.g. "addon_update"         */
    bool                 by_device;     /* the actor is a job of the device, not a
                                           request: logged via the device, not
                                           via HTTP (2026-12-30)              */
    const char          *want_from;     /* NULL: no check. Else the version the
                                           add-on's folder holds must be exactly
                                           this ("" = none, a new install), else
                                           409 `the add-on changed ...`, checked
                                           under the folder lock (2026-12-30) */
} addon_install_opts_t;

/** How an install from a buffer ended. */
typedef struct
{
    int  status;                        /* 200, or the refusal's HTTP code    */
    char error[192];                    /* the refusal's sentence, else ""    */
    char id[ADDON_ID_LEN];              /* set on success                     */
    char version[ADDON_VERSION_LEN];
    char name[32];
    char from[ADDON_VERSION_LEN];       /* the old version ("" on a new one)  */
    bool upgrade;
    bool settings_kept;                 /* its settings section existed       */
} addon_install_result_t;

/** Install the .wca package in @p pkg (a ustar archive, as POST
 *  /api/addons/install takes it) through the same flow: the package is
 *  checked whole, staged in /data/addons/.inst and swapped in with one
 *  rename; a restart starts the new code. The same refusals (409 while an
 *  install, an uninstall or a disable runs, 409 with 8 add-ons, 409 while an
 *  .old_<id> is left, 413 over addon_manager_package_max()).
 *  When @p o names an id, a version or permissions, the package's
 *  manifest.json must match them (the permissions as effective sets), read
 *  before any other file is written: 400 `the package is <id> <version>, the
 *  release list says <id> <version>` or 400 `the package asks for other
 *  permissions than the release list says`.
 *  @param o NULL: no checks, an empty actor.
 *  @return ESP_OK installed (r->status 200); ESP_FAIL refused (r->status and
 *          r->error say why); ESP_ERR_INVALID_ARG for a NULL @p pkg or @p r.
 *  Blocks for the writes; not for the HTTP server's own task. */
esp_err_t addon_manager_install_buffer(const uint8_t *pkg, size_t len,
                                       const addon_install_opts_t *o,
                                       addon_install_result_t *r);

/** An install from a buffer is running or being claimed (2026-12-30): a
 *  restart waits for it (the composition root's restart hold). Any task. */
bool addon_manager_install_busy(void);

/** The largest package install_buffer takes (204800 bytes, as the route). */
size_t addon_manager_package_max(void);

/* ---- permissions, public and pure (addon_perm_core.c, 2026-12-30) ---------- */

/** Read permission names (the manifest's spellings and rules) into @p out:
 *  `serial`, `serial:VID:PID` (up to 4), `values.read`, `events.read`,
 *  `store`, `secrets`, `logger`, `sd`, `ble.state`, `ble.scan`,
 *  `ble.connect`, `publish`. A name of 32 characters or more, an unknown
 *  one, an empty one, a fifth serial id, or more than 255 names refuses the
 *  whole list (default deny). @p out is cleared first.
 *  @return ESP_OK, or ESP_ERR_INVALID_ARG with the sentence in @p why. */
esp_err_t addon_manager_perms_parse(const char *const *names, size_t n,
                                    addon_perms_t *out, char *why, size_t cap);

/** How many permissions @p neu has that @p old does not cover, and their
 *  manifest spellings, comma separated (no space), into @p names_out (cut at
 *  a name; NULL allowed). Implied: ble.scan and ble.connect include
 *  ble.state; a plain `serial` covers every serial:VID:PID. */
size_t addon_manager_perms_added(const addon_perms_t *old,
                                 const addon_perms_t *neu, char *names_out,
                                 size_t cap);

/** The two sets grant the same (ble.scan and ble.connect include ble.state, a
 *  plain `serial` covers every serial:VID:PID): addon_perm_core.c, 2026-12-30. */
bool addon_perms_same(const addon_perms_t *a, const addon_perms_t *b);

/** Whether the @p running firmware satisfies a release's @p min_fw, a bare
 *  version `X.Y.Z[-alfa.N|-beta.N]` (2026-12-30): the rule an install applies
 *  to a package's `firmware` field `>=<min_fw>`. A bare X.Y.Z accepts any
 *  build of X.Y.Z, its betas too; a named pre-release uses the strict order.
 *  NULL or empty @p min_fw: true. A @p min_fw that is not that grammar:
 *  false. A @p running that does not parse counts as 0.0.0. Pure. */
bool addon_manager_firmware_ok(const char *min_fw, const char *running);

#ifdef __cplusplus
}
#endif
