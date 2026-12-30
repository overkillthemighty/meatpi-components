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
 * @file test_hooks_live.c
 * @brief The action queue (its entries filled and copied outside the
 *        lock) and a run of the add-on as the rules see it: an action
 *        taken only while it runs and has a handler, a full queue and an
 *        action of an ended run dropped and counted, what a stop clears
 *        and the status edges it announces; an add-on's part of
 *        GET /api/addons, whole or without its hooks, never cut.
 */
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "addon_manager_private.h"

static addon_actq_t q;
static addon_hstate_t hs;

static void fresh(void)
{
    memset(&q, 0, sizeof(q));
    memset(&hs, 0, sizeof(hs));
}

/* a whole action, as the glue sends it: enqueue, fill, commit */
static esp_err_t send(uint8_t action, int32_t n, bool *wake)
{
    int idx = -1;
    esp_err_t err = addon_hs_enqueue(&hs, &q, 1, action, &idx);

    if (err == ESP_OK)
    {
        q.q[idx].n = 1;
        q.q[idx].args[0].type = ADDON_VAL_INT;
        q.q[idx].args[0].v.i = n;
        *wake = addon_actq_commit(&q, idx);
    }

    return err;
}

/* addon_run's side: take, copy, release */
static bool take(addon_act_msg_t *out)
{
    int idx = addon_actq_take(&q);

    if (idx < 0)
    {
        return false;
    }

    *out = q.q[idx];
    addon_actq_release(&q);
    return true;
}

void test_hooks_queue_states(void)
{
    addon_act_msg_t m;

    fresh();
    TEST_ASSERT_FALSE(addon_actq_ready(&q));
    TEST_ASSERT_EQUAL(-1, addon_actq_take(&q));

    /* claimed but not filled: addon_run does not take it, and the commit
       of the oldest says to wake addon_run */
    int a = addon_actq_claim(&q);
    int b = addon_actq_claim(&q);

    TEST_ASSERT_EQUAL(0, a);
    TEST_ASSERT_EQUAL(1, b);
    TEST_ASSERT_FALSE(addon_actq_ready(&q));
    TEST_ASSERT_EQUAL(-1, addon_actq_take(&q));
    TEST_ASSERT_FALSE(addon_actq_commit(&q, b));       /* not the oldest */
    TEST_ASSERT_FALSE(addon_actq_ready(&q));            /* a still fills */
    TEST_ASSERT_TRUE(addon_actq_commit(&q, a));
    TEST_ASSERT_TRUE(addon_actq_ready(&q));

    /* taken: the entry stays claimed (TAKING) until it is released */
    TEST_ASSERT_EQUAL(a, addon_actq_take(&q));
    TEST_ASSERT_EQUAL(2, q.n);
    TEST_ASSERT_EQUAL(-1, addon_actq_take(&q));         /* one at a time */
    addon_actq_release(&q);
    TEST_ASSERT_EQUAL(1, q.n);
    TEST_ASSERT_TRUE(take(&m));
    TEST_ASSERT_EQUAL(0, q.n);
    addon_actq_release(&q);                             /* nothing taken */
    TEST_ASSERT_EQUAL(0, q.n);

    /* full: no claim; it wraps once one is free */
    for (int i = 0; i < ADDON_ACTQ_LEN; i++)
    {
        int k = addon_actq_claim(&q);

        TEST_ASSERT_TRUE(k >= 0);
        (void)addon_actq_commit(&q, k);
    }

    TEST_ASSERT_EQUAL(-1, addon_actq_claim(&q));
    TEST_ASSERT_TRUE(take(&m));
    TEST_ASSERT_EQUAL(2 % ADDON_ACTQ_LEN, addon_actq_claim(&q));
}

void test_hooks_action_reaches_a_live_run(void)
{
    addon_act_msg_t m;
    bool wake = false;

    fresh();

    /* not running: refused, not counted */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, send(0, 1, &wake));
    TEST_ASSERT_EQUAL(0, hs.actions_dropped);
    TEST_ASSERT_EQUAL(0, q.n);

    /* running, no handler: dropped and counted */
    addon_hs_start(&hs);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, send(0, 1, &wake));
    TEST_ASSERT_EQUAL(1, hs.actions_dropped);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, send(ADDON_ACTIONS_PER_ADDON, 1,
                                              &wake));
    TEST_ASSERT_EQUAL(2, hs.actions_dropped);

    /* with its handler: queued for this run, the first wakes addon_run */
    hs.handlers = 1u << 0;
    TEST_ASSERT_EQUAL(ESP_OK, send(0, 7, &wake));
    TEST_ASSERT_TRUE(wake);
    TEST_ASSERT_EQUAL(ESP_OK, send(0, 8, &wake));
    TEST_ASSERT_FALSE(wake);
    TEST_ASSERT_TRUE(take(&m));
    TEST_ASSERT_EQUAL(1, m.slot);
    TEST_ASSERT_EQUAL(0, m.action);
    TEST_ASSERT_EQUAL(hs.gen, m.gen);
    TEST_ASSERT_EQUAL(7, m.args[0].v.i);
    TEST_ASSERT_TRUE(addon_hs_current(&hs, m.gen, true));
    TEST_ASSERT_EQUAL(2, hs.actions_dropped);

    /* no VM: dropped and counted */
    TEST_ASSERT_TRUE(take(&m));
    TEST_ASSERT_EQUAL(8, m.args[0].v.i);
    TEST_ASSERT_FALSE(addon_hs_current(&hs, m.gen, false));
    TEST_ASSERT_EQUAL(3, hs.actions_dropped);
}

void test_hooks_full_queue_drops(void)
{
    bool wake = false;

    fresh();
    addon_hs_start(&hs);
    hs.handlers = 1u << 1;

    for (int i = 0; i < ADDON_ACTQ_LEN; i++)
    {
        TEST_ASSERT_EQUAL(ESP_OK, send(1, i, &wake));
    }

    TEST_ASSERT_EQUAL(0, hs.actions_dropped);
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, send(1, 99, &wake));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, send(1, 99, &wake));
    TEST_ASSERT_EQUAL(2, hs.actions_dropped);
    TEST_ASSERT_EQUAL(ADDON_ACTQ_LEN, q.n);
}

void test_hooks_stop_clears(void)
{
    addon_act_msg_t m;
    uint8_t hint[ADDON_STATUSES_PER_ADDON];
    bool wake = false;

    fresh();
    addon_hs_start(&hs);
    hs.handlers = 0x3;
    TEST_ASSERT_TRUE(addon_hs_set_status(&hs, 0, true));
    TEST_ASSERT_FALSE(addon_hs_set_status(&hs, 0, true));    /* no edge */
    TEST_ASSERT_TRUE(addon_hs_set_status(&hs, 2, true));
    TEST_ASSERT_FALSE(addon_hs_set_status(&hs, ADDON_STATUSES_PER_ADDON,
                                          true));
    hs.val[0].type = ADDON_VAL_INT;
    hs.val[0].v.i = 5;
    hs.val[ADDON_VALUES_PER_ADDON - 1].type = ADDON_VAL_STR;

    /* an action queued for this run, then the stop */
    TEST_ASSERT_EQUAL(ESP_OK, send(1, 1, &wake));

    uint32_t gen = hs.gen;
    uint8_t n = addon_hs_stop(&hs, 3, hint);

    /* the statuses that were on, for their edges; all false now */
    TEST_ASSERT_EQUAL(2, n);
    TEST_ASSERT_EQUAL(0, hint[0]);
    TEST_ASSERT_EQUAL(2, hint[1]);

    for (int i = 0; i < ADDON_STATUSES_PER_ADDON; i++)
    {
        TEST_ASSERT_FALSE(hs.status_on[i]);
    }

    /* the values missing, the handlers forgotten, the run moved on */
    char text[64];

    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND, addon_val_render(&hs.val[0], text,
                                                          sizeof(text)));
    TEST_ASSERT_EQUAL(ADDON_VAL_NONE, hs.val[ADDON_VALUES_PER_ADDON - 1].type);
    TEST_ASSERT_EQUAL(0, hs.handlers);
    TEST_ASSERT_FALSE(hs.live);
    TEST_ASSERT_EQUAL(gen + 1, hs.gen);

    /* no new action, not counted; the queued one is dropped and counted
       when addon_run takes it, even once the add-on runs again */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, send(1, 2, &wake));
    TEST_ASSERT_EQUAL(0, hs.actions_dropped);
    addon_hs_start(&hs);
    TEST_ASSERT_TRUE(take(&m));
    TEST_ASSERT_FALSE(addon_hs_current(&hs, m.gen, true));
    TEST_ASSERT_EQUAL(1, hs.actions_dropped);

    /* a stop with no status on announces nothing; one past n_status is
       cleared but not announced */
    hs.status_on[3] = true;
    TEST_ASSERT_EQUAL(0, addon_hs_stop(&hs, 3, hint));
    TEST_ASSERT_FALSE(hs.status_on[3]);
}

static bool json_ok(const char *text, size_t len, const char *close)
{
    static char doc[4096];

    snprintf(doc, sizeof(doc), "%.*s%s", (int)len, text, close);

    cJSON *root = cJSON_Parse(doc);
    bool ok = root != NULL;

    cJSON_Delete(root);
    return ok;
}

void test_hooks_http_part(void)
{
    static char buf[4000];
    static addon_info_t a;
    static addon_hooks_view_t v;
    const char head[] = "{\"addons\":[";
    addon_out_t o = { buf, sizeof(buf), 0 };

    memset(&a, 0, sizeof(a));
    memset(&v, 0, sizeof(v));
    snprintf(a.id, sizeof(a.id), "demo");
    snprintf(a.version, sizeof(a.version), "1");
    v.hooked = true;
    v.n_values = ADDON_VALUES_PER_ADDON;

    for (int i = 0; i < ADDON_VALUES_PER_ADDON; i++)
    {
        snprintf(v.value[i].name, sizeof(v.value[i].name), "v%d", i);
        v.val[i].type = ADDON_VAL_STR;
        memset(v.val[i].v.s, '"', ADDON_VAL_STR_LEN - 1); /* 2 bytes each */
    }

    /* room enough: the whole part, after the answer's head */
    o.len = (size_t)snprintf(buf, sizeof(buf), "%s", head);
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    TEST_ASSERT_TRUE(json_ok(buf, o.len, "]}"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"values\":["));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"permissions\":[]"));

    /* the granted set, as the manifest spells it */
    (void)addon_perm_add(&a.perms, "serial:10c4:ea60");
    (void)addon_perm_add(&a.perms, "store");
    a.serial_errors = 3;
    a.logger_dropped = 7;               /* 2026-12-18 */
    (void)addon_perm_add(&a.perms, "logger");
    (void)addon_perm_add(&a.perms, "sd");
    o.len = 0;
    TEST_ASSERT_EQUAL(ADDON_PART_WHOLE, addon_json_part(&o, &a, &v, true));
    TEST_ASSERT_TRUE(json_ok(buf, o.len, ""));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"permissions\":[\"serial:10c4:ea60\","
                                     "\"store\",\"logger\",\"sd\"]"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"serial_errors\":3"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"logger_dropped\":7"));

    /* the first add-on too long: the head kept, the part without hooks */
    o.cap = 760;                        /* 660 before the logger fields, 720 before restartable */
    o.len = (size_t)snprintf(buf, sizeof(buf), "%s", head);
    TEST_ASSERT_EQUAL(ADDON_PART_NO_HOOKS, addon_json_part(&o, &a, &v, true));
    TEST_ASSERT_EQUAL(0, strncmp(buf, head, strlen(head)));
    TEST_ASSERT_TRUE(json_ok(buf, o.len, "]}"));
    TEST_ASSERT_NOT_NULL(strstr(buf, "\"hooks_omitted\":true}"));
    TEST_ASSERT_NULL(strstr(buf, "\"values\""));

    /* a later one: its comma first, what was written before kept */
    size_t before = o.len;

    TEST_ASSERT_EQUAL(ADDON_PART_NO_HOOKS, addon_json_part(&o, &a, &v,
                                                           false));
    TEST_ASSERT_EQUAL(',', buf[before]);
    TEST_ASSERT_TRUE(json_ok(buf, o.len, "]}"));

    /* not even the base fits: nothing of it written */
    o.cap = o.len + 8;
    before = o.len;
    TEST_ASSERT_EQUAL(ADDON_PART_NONE, addon_json_part(&o, &a, &v, false));
    TEST_ASSERT_EQUAL(before, o.len);
}
