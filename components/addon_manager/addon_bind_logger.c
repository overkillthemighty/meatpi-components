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
 * @file addon_bind_logger.c
 * @brief The `logger` permission's binding (2026-12-18), registered in a VM
 *        only when the manifest grants it.
 *
 *   logger.write(name, number) -> bool   one number into the data logger's
 *                 params stream as `<add-on id>.<name>`; name 1 to 31 of
 *                 a-z 0-9 _ (else value_error), the number an int or a real
 *                 (else type_error). false: refused, logger.error() says why
 *   logger.error() -> text | nil         why the last write was refused:
 *                 no_logger (nothing wired), names (a 17th name), rate (over
 *                 20 writes in 10 s), refused (the logger did not take it)
 *
 * The logger itself is behind a sink the composition root wires
 * (addon_manager_set_logger_sink()): this component does not depend on
 * data_logger. A refused write counts in `logger_dropped` of the add-on's
 * entry in GET /api/addons.
 */
#include "addon_manager_private.h"

#include <math.h>
#include <stdio.h>

#include "berry.h"

static addon_logger_sink_fn s_sink;     /* set once at boot, read by addon_run */

void addon_manager_set_logger_sink(addon_logger_sink_fn fn)
{
    s_sink = fn;
}

static addon_slot_t *cur(bvm *vm)
{
    addon_slot_t *s = addon_vm_current();

    if (s == NULL)
    {
        be_raise(vm, "internal_error", "no add-on is running");
    }

    return s;
}

/* the write is refused: @p why kept for logger.error(), the refusal counted */
static int refuse(bvm *vm, addon_slot_t *s, const char *why)
{
    snprintf(s->logger_why, sizeof(s->logger_why), "%s", why);
    s->logger_dropped++;
    be_pushbool(vm, false);
    be_return(vm);
}

static int l_write(bvm *vm)
{
    addon_slot_t *s = cur(vm);
    double value = 0.0;

    if (be_top(vm) < 2 || !be_isstring(vm, 1))
    {
        be_raise(vm, "type_error", "logger.write(name, number)");
    }

    if (be_isint(vm, 2))
    {
        value = (double)be_toint(vm, 2);
    }
    else if (be_isreal(vm, 2))
    {
        value = (double)be_toreal(vm, 2);
    }
    else
    {
        be_raise(vm, "type_error", "logger.write: the value is an int or a real");
    }

    const char *name = be_tostring(vm, 1);

    if (!addon_logger_name_ok(name))
    {
        be_raise(vm, "value_error", "logger.write: a name is 1 to 31 of a-z 0-9 _");
    }

    s->logger_why[0] = '\0';

    if (s_sink == NULL)
    {
        return refuse(vm, s, "no_logger");
    }

    addon_logger_verdict_t v = addon_logger_admit(&s->logger, name, addon_now_ms());

    if (v != ADDON_LOGGER_OK)
    {
        return refuse(vm, s, addon_logger_reason(v));
    }

    if (!isfinite(value) || s_sink(s->man.id, name, value) != ESP_OK)
    {
        return refuse(vm, s, "refused");
    }

    be_pushbool(vm, true);
    be_return(vm);
}

static int l_error(bvm *vm)
{
    addon_slot_t *s = cur(vm);

    if (s->logger_why[0] == '\0')
    {
        be_return_nil(vm);
    }

    be_pushstring(vm, s->logger_why);
    be_return(vm);
}

void addon_bind_logger_register(bvm *vm)
{
    be_newmodule(vm);
    be_setname(vm, -1, "logger");
    be_pushntvfunction(vm, l_write);
    be_setmember(vm, -2, "write");
    be_pop(vm, 1);
    be_pushntvfunction(vm, l_error);
    be_setmember(vm, -2, "error");
    be_pop(vm, 1);
    be_setglobal(vm, "logger");
    be_pop(vm, 1);
}
