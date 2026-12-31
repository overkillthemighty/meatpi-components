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
 * @file addon_wca.h
 * @brief Internal (2026-12-29): the .wca add-on package, an uncompressed
 *        ustar archive, read as a stream (addon_wca_core.c, pure, host
 *        tested) and installed by POST /api/addons/install
 *        (addon_install.c). The sentences of every refusal are in one
 *        table in addon_wca_core.c.
 */
#pragma once

#include "addon_uninstall.h"

#define ADDON_WCA_FILES_MAX   32
#define ADDON_WCA_NAME_LEN    32        /* 31 characters + NUL             */
#define ADDON_WCA_RECORD      10240     /* tar pads an archive to this     */
#define ADDON_INST_DIR        ADDON_ROOT "/.inst"
#define ADDON_OLD_PREFIX      ".old_"   /* + the id: an upgrade's old folder */
#define ADDON_WCA_RAW \
    (ADDON_SRC_MAX + 64 * 1024 + ADDON_MANIFEST_MAX + 33 * 512 + 1024 + \
     ADDON_WCA_FILES_MAX * 511)       /* + the data padding of each file */
/** The most a package may be: the sum above rounded up to a whole record. */
#define ADDON_WCA_MAX \
    (((ADDON_WCA_RAW + ADDON_WCA_RECORD - 1) / ADDON_WCA_RECORD) * \
     ADDON_WCA_RECORD)
#define ADDON_WCA_MSG_LEN     192

#define ADDON_WCA_MANIFEST    "manifest.json"

/** Why a package is refused; the sentence is addon_wca_text(). */
typedef enum
{
    ADDON_WCA_OK = 0,
    ADDON_WCA_E_ARCHIVE,        /* bad magic or checksum, bytes after the end */
    ADDON_WCA_E_NOT_PLAIN,      /* a folder, link or extended header       */
    ADDON_WCA_E_NOT_TOP,        /* a name with a folder, or a prefix       */
    ADDON_WCA_E_NAME,           /* a file an add-on cannot have            */
    ADDON_WCA_E_FIRST,          /* manifest.json is not the first file     */
    ADDON_WCA_E_DUPLICATE,
    ADDON_WCA_E_TOO_MANY,
    ADDON_WCA_E_MANIFEST_BIG,
    ADDON_WCA_E_UI_BIG,
    ADDON_WCA_E_SRC_BIG,
    ADDON_WCA_E_TRUNCATED,
    ADDON_WCA_E_NO_MAIN,
    ADDON_WCA_E_FW_NEEDS,
    ADDON_WCA_E_FW_FORM,
    ADDON_WCA_E_COUNT
} addon_wca_err_t;

/** What the glue does with the files. Each returns NULL, or a sentence
 *  that stops the parse and is handed back by addon_wca_feed(). */
typedef struct
{
    const char *(*file_begin)(void *ctx, const char *name, size_t size);
    const char *(*file_data)(void *ctx, const uint8_t *data, size_t n);
    /* manifest.json: addon_wca_manifest() holds it whole by now */
    const char *(*file_end)(void *ctx, const char *name);
} addon_wca_ops_t;

typedef enum
{
    ADDON_WCA_HEADER = 0,       /* collecting a 512-byte header            */
    ADDON_WCA_DATA,
    ADDON_WCA_PAD,
    ADDON_WCA_TRAILER,          /* after the two zero blocks               */
} addon_wca_state_t;

typedef struct
{
    uint8_t           hdr[512];
    uint16_t          hdr_fill;
    addon_wca_state_t state;
    char              name[ADDON_WCA_NAME_LEN];     /* the current file    */
    size_t            remain;                       /* its data left       */
    size_t            pad;                          /* padding left        */
    uint8_t           zero_blocks;
    uint8_t           n_files;
    bool              is_manifest;
    bool              manifest_done;
    uint32_t          src_total;                    /* all .be files       */
    size_t            ui_max;
    size_t            mlen;
    const char       *failed;                       /* sticky              */
    char              seen[ADDON_WCA_FILES_MAX][ADDON_WCA_NAME_LEN];
    char              manifest[ADDON_MANIFEST_MAX + 1];
    char              msg[ADDON_WCA_MSG_LEN];
} addon_wca_t;

/** Start a package; @p ui_max is the cap on ui.json in bytes. */
void addon_wca_init(addon_wca_t *w, size_t ui_max);

/** Feed the next @p len bytes (any split). @return NULL, or the refusal's
 *  sentence (also on every later call); it stays valid while @p w does. */
const char *addon_wca_feed(addon_wca_t *w, const uint8_t *data, size_t len,
                           const addon_wca_ops_t *ops, void *ctx);

/** The body is over: NULL when it ended cleanly with the manifest in. */
const char *addon_wca_finish(addon_wca_t *w);

/** The manifest's text (NUL-terminated) and length. */
const char *addon_wca_manifest(const addon_wca_t *w, size_t *len);

/** The sentence of @p e into @p buf; @p a and @p b fill its blanks (the
 *  file name; the wanted and the running version). */
const char *addon_wca_text(addon_wca_err_t e, const char *a, const char *b,
                           char *buf, size_t cap);

/** After finish: the manifest's @p main is in the package (else the
 *  sentence, in w->msg). */
const char *addon_wca_main_check(addon_wca_t *w, const char *main);

/** The manifest's `firmware` @p want against the @p running version:
 *  ADDON_WCA_OK, ADDON_WCA_E_FW_NEEDS or ADDON_WCA_E_FW_FORM. @p want is
 *  empty, `>=X.Y.Z` (any build of X.Y.Z or later, a beta of X.Y.Z too), or
 *  `>=X.Y.Z-alfa.N` / `>=X.Y.Z-beta.N` (2026-12-30: fw_update's order, a
 *  pre-release below its release, alfa below beta, N by number).
 *  addon_wca_check.c. */
addon_wca_err_t addon_wca_firmware_ok(const char *want, const char *running);

/** 2026-12-30 (addon_wca_check.c): the manifest read from a package against
 *  what a release list names (@p o, may be NULL): NULL when it fits, else the
 *  400 sentence in @p buf. */
const char *addon_wca_want_check(const addon_manifest_t *man,
                                 const addon_install_opts_t *o, char *buf,
                                 size_t cap);

/** 2026-12-30 (addon_wca_check.c): the version the add-on's folder holds now
 *  (@p held, "" none) against what an update started from
 *  (@p o->want_from, NULL: no check): NULL when it is the same, else the 409
 *  sentence (ADDON_WCA_FMT_CHANGED) in @p buf. */
const char *addon_wca_from_check(const addon_install_opts_t *o, const char *held,
                                 char *buf, size_t cap);

/* ---- what the install route says and does (pure, tested) --------------- */

/* the refusals of POST /api/addons/install that are not the package's */
#define ADDON_WCA_ERR_LENGTH "the package's size is needed (Content-Length)"
#define ADDON_WCA_ERR_BUSY "another add-on is being installed"
#define ADDON_WCA_ERR_WRITE "the add-on's files could not be written: try again"
#define ADDON_WCA_ERR_KEEP \
    "the add-on's own files could not be kept: nothing was changed"
#define ADDON_WCA_ERR_PUTBACK \
    "the add-on's folder could not be put back: restart the WiCAN to restore it"
#define ADDON_WCA_ERR_SWAP \
    "the add-on could not be put in place: nothing was changed"
/* 2026-12-29: + the id; an .old_<id> is still there (409) */
#define ADDON_WCA_FMT_UNFINISHED \
    "an earlier update of %s is not finished: restart the WiCAN, then try again"
/* 2026-12-29: + the id; the uninstall could not remove .old_<id> (500) */
#define ADDON_WCA_FMT_OLD_KEPT \
    "the earlier copy of %s could not be removed: restart the WiCAN and try again"
/* 2026-12-29: + the id; the second 409 of an uninstall */
#define ADDON_WCA_FMT_STOPPED_BUSY \
    "%s was stopped, but an install is running: try the uninstall again when " \
    "it is done"
/* 2026-12-29: load() in a slot whose folder was replaced (io_error) */
#define ADDON_WCA_LOAD_REPLACED "updated: restart the WiCAN to load new files"
/* 2026-12-30: the release list names other permissions than the manifest */
#define ADDON_WCA_ERR_PERMS \
    "the package asks for other permissions than the release list says"
#define ADDON_WCA_ERR_RESERVED "manifest.json: the id install is reserved"
#define ADDON_WCA_ERR_MANIFEST "manifest.json: " /* + the manifest's sentence */
/* the add-on is not the version the update was checked against (2026-12-30) */
#define ADDON_WCA_FMT_CHANGED \
    "the add-on changed while the update was fetched (it was %s, it is now %s)"
#define ADDON_WCA_FMT_BIG "the package is larger than %u KB"
/* 2026-12-29: a slot whose folder an upgrade replaced; + the new version */
#define ADDON_WCA_FMT_REPLACED "updated to %s: restart the WiCAN to start it"
#define ADDON_WCA_FMT_FULL \
    "%d add-ons are installed already: the most this firmware runs"

/** A file of the folder that a package can bring (manifest.json, ui.json,
 *  any .be file): an upgrade replaces these and copies every other file. */
bool addon_wca_is_package_name(const char *name);

/** The security log's detail: `<id> installed <version>` or
 *  `<id> upgraded <version>`, cut to @p cap. @return its length. */
size_t addon_wca_audit(char *buf, size_t cap, const char *id,
                       const char *version, bool upgrade);

/** The 200 answer. @p from is the old version ("" on a new install),
 *  @p kept: the settings section existed. @return its length, 0 when it
 *  did not fit @p cap. */
size_t addon_wca_answer(char *buf, size_t cap, const char *id,
                        const char *version, const char *name,
                        const char *from, bool upgrade, bool kept);

/** Remove a folder nobody wants (an .old_<id>, from addon_install_recover.c):
 *  its manifest.json first, then the tree, so boot recovery can never take
 *  a half-removed one for a folder to restore. @return true when the folder
 *  is gone afterwards (2026-12-29). */
bool addon_install_discard(const char *folder);

/** What boot recovery does with one .old_<id> (2026-12-29): the three
 *  facts are looked up by the caller. */
typedef enum
{
    ADDON_RECOVER_DISCARD,      /* remove .old_<id>                       */
    ADDON_RECOVER_RESTORE,      /* rename .old_<id> to <id>               */
    ADDON_RECOVER_REPLACE       /* remove <id> (no manifest), then restore */
} addon_recover_t;

/** A good .old_<id> (its manifest.json is there) is put back when <id> is
 *  missing, or when <id> is there without a manifest.json (a kv.json or a
 *  disabled flag written into a folder the failed put-back left empty);
 *  every other case is the leftover of a finished swap or an uninstall. */
addon_recover_t addon_recover_action(bool dir_exists, bool dir_manifest,
                                     bool old_manifest);
