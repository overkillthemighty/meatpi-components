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
 * @file test_main.c
 * @brief Host suite for ext_manager: the pure table (sorting, the packs
 *        left out, the phases, a failed pack) and the section itself,
 *        where three test packs and the two example packs sit, as the
 *        packs of a firmware build do.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "ext_manager.h"
#include "ext_manager_private.h"

extern char g_trace[512];
extern const ext_manager_ext_t g_syn_a;
extern const ext_manager_ext_t g_syn_b;
extern const ext_manager_ext_t g_syn_c;

static const ext_manager_ext_t *s_skipped[4];
static ext_skip_t s_skip_why[4];
static size_t s_n_skipped;
static size_t s_n_failed;

static void record_skip(const ext_manager_ext_t *ext, ext_skip_t why)
{
    if (s_n_skipped < 4)
    {
        s_skipped[s_n_skipped] = ext;
        s_skip_why[s_n_skipped] = why;
    }

    s_n_skipped++;
}

static void record_fail(const ext_manager_ext_t *ext, ext_phase_t ph,
                        esp_err_t err)
{
    (void)ext;
    (void)ph;
    (void)err;
    s_n_failed++;
}

void setUp(void)
{
    g_trace[0] = '\0';
    s_n_skipped = 0;
    s_n_failed = 0;
}

void tearDown(void)
{
}

static void test_build_sorts_by_order_then_name(void)
{
    static const ext_manager_ext_t z = { .name = "z", .order = 1 };
    static const ext_manager_ext_t y = { .name = "y", .order = 1 };
    static const ext_manager_ext_t neg = { .name = "neg", .order = -100 };
    static const ext_manager_ext_t big = { .name = "a_big", .order = 1000 };
    const ext_manager_ext_t *in[] = { &big, &z, &neg, &y };
    ext_table_t t;

    TEST_ASSERT_EQUAL(4, ext_table_build(&t, in, 4, record_skip));
    TEST_ASSERT_EQUAL_STRING("neg", t.ext[0]->name);
    TEST_ASSERT_EQUAL_STRING("y", t.ext[1]->name);
    TEST_ASSERT_EQUAL_STRING("z", t.ext[2]->name);
    TEST_ASSERT_EQUAL_STRING("a_big", t.ext[3]->name);
    TEST_ASSERT_EQUAL(0, s_n_skipped);
}

static void test_build_leaves_out_empty_and_nameless(void)
{
    static const ext_manager_ext_t nameless = { .name = NULL, .order = 1 };
    static const ext_manager_ext_t empty = { .name = "", .order = 1 };
    const ext_manager_ext_t *in[] = { NULL, &nameless, &g_syn_a, &empty };
    ext_table_t t;

    TEST_ASSERT_EQUAL(1, ext_table_build(&t, in, 4, record_skip));
    TEST_ASSERT_EQUAL(3, s_n_skipped);
    TEST_ASSERT_EQUAL(EXT_SKIP_NULL, s_skip_why[0]);
    TEST_ASSERT_EQUAL(EXT_SKIP_NULL, s_skip_why[1]);
    TEST_ASSERT_EQUAL(EXT_SKIP_NULL, s_skip_why[2]);
    TEST_ASSERT_EQUAL(0, ext_table_build(&t, NULL, 3, NULL));
}

static void test_build_keeps_the_first_of_a_name(void)
{
    static const ext_manager_ext_t again = { .name = "syn_a", .order = -1 };
    const ext_manager_ext_t *in[] = { &g_syn_a, &again };
    ext_table_t t;

    TEST_ASSERT_EQUAL(1, ext_table_build(&t, in, 2, record_skip));
    TEST_ASSERT_EQUAL_PTR(&g_syn_a, t.ext[0]);
    TEST_ASSERT_EQUAL(1, s_n_skipped);
    TEST_ASSERT_EQUAL_PTR(&again, s_skipped[0]);
    TEST_ASSERT_EQUAL(EXT_SKIP_DUPLICATE, s_skip_why[0]);
}

static void test_build_is_bounded(void)
{
    static ext_manager_ext_t many[EXT_MANAGER_MAX + 2];
    static char names[EXT_MANAGER_MAX + 2][8];
    const ext_manager_ext_t *in[EXT_MANAGER_MAX + 2];
    ext_table_t t;

    for (int i = 0; i < EXT_MANAGER_MAX + 2; i++)
    {
        snprintf(names[i], sizeof(names[i]), "p%02d", i);
        many[i].name = names[i];
        many[i].order = EXT_MANAGER_MAX + 2 - i; /* reversed */
        in[i] = &many[i];
    }

    /* the 16 lowest in order are kept, whatever the section's order:
       p00 and p01 (the highest orders, first in the section) go */
    TEST_ASSERT_EQUAL(EXT_MANAGER_MAX,
                      ext_table_build(&t, in, EXT_MANAGER_MAX + 2,
                                      record_skip));
    TEST_ASSERT_EQUAL(2, s_n_skipped);
    TEST_ASSERT_EQUAL(EXT_SKIP_FULL, s_skip_why[0]);
    TEST_ASSERT_EQUAL(EXT_SKIP_FULL, s_skip_why[1]);
    TEST_ASSERT_EQUAL_STRING("p00", s_skipped[0]->name);
    TEST_ASSERT_EQUAL_STRING("p01", s_skipped[1]->name);
    TEST_ASSERT_EQUAL_STRING("p17", t.ext[0]->name); /* the lowest */
    TEST_ASSERT_EQUAL_STRING("p02", t.ext[EXT_MANAGER_MAX - 1]->name);
}

static void test_run_in_order_and_stop_in_reverse(void)
{
    const ext_manager_ext_t *in[] = { &g_syn_a, &g_syn_c };
    ext_table_t t;

    (void)ext_table_build(&t, in, 2, NULL);
    TEST_ASSERT_EQUAL(ESP_OK, ext_table_run(&t, EXT_PHASE_INIT, record_fail));
    TEST_ASSERT_EQUAL_STRING("syn_c.init syn_a.init ", g_trace);

    g_trace[0] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, ext_table_run(&t, EXT_PHASE_START, NULL));
    /* a failed stop is reported, never marks the pack */
    TEST_ASSERT_EQUAL(ESP_FAIL, ext_table_run(&t, EXT_PHASE_STOP, NULL));
    TEST_ASSERT_EQUAL_STRING("syn_c.start syn_a.start syn_a.stop syn_c.stop ",
                             g_trace);
    TEST_ASSERT_FALSE(t.failed[0]);
    TEST_ASSERT_EQUAL(0, s_n_failed);
}

static void test_failed_pack_gets_no_further_call(void)
{
    const ext_manager_ext_t *in[] = { &g_syn_a, &g_syn_b, &g_syn_c };
    ext_table_t t;

    (void)ext_table_build(&t, in, 3, NULL);
    /* syn_b's init fails; the others' still run, the first error back */
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      ext_table_run(&t, EXT_PHASE_INIT, record_fail));
    TEST_ASSERT_EQUAL_STRING("syn_c.init syn_a.init syn_b.init ", g_trace);
    /* syn_c's init_late fails */
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM,
                      ext_table_run(&t, EXT_PHASE_INIT_LATE, record_fail));
    TEST_ASSERT_EQUAL(2, s_n_failed);

    g_trace[0] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, ext_table_run(&t, EXT_PHASE_START, record_fail));
    TEST_ASSERT_EQUAL(ESP_OK, ext_table_run(&t, EXT_PHASE_STOP, record_fail));
    TEST_ASSERT_EQUAL(ESP_OK, ext_table_run(&t, EXT_PHASE_ON_RESTART, NULL));
    TEST_ASSERT_EQUAL_STRING("syn_a.start syn_a.stop syn_a.on_restart ",
                             g_trace);
    TEST_ASSERT_EQUAL(2, s_n_failed);
}

static void test_has_and_phase_names(void)
{
    const ext_manager_ext_t *in[] = { &g_syn_b, &g_syn_c };
    ext_table_t t;

    (void)ext_table_build(&t, in, 2, NULL);
    TEST_ASSERT_TRUE(ext_table_has(&t, EXT_PHASE_INIT_LATE));
    TEST_ASSERT_FALSE(ext_table_has(&t, EXT_PHASE_ON_RESTART));
    TEST_ASSERT_FALSE(ext_table_has(&t, EXT_PHASE_START_LATE));
    TEST_ASSERT_FALSE(ext_table_has(NULL, EXT_PHASE_INIT));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      ext_table_run(&t, EXT_PHASE_COUNT, NULL));
    TEST_ASSERT_EQUAL_STRING("init_early",
                             ext_phase_name(EXT_PHASE_INIT_EARLY));
    TEST_ASSERT_EQUAL_STRING("start_late",
                             ext_phase_name(EXT_PHASE_START_LATE));
    TEST_ASSERT_EQUAL_STRING("on_restart",
                             ext_phase_name(EXT_PHASE_ON_RESTART));
    TEST_ASSERT_EQUAL_STRING("?", ext_phase_name(EXT_PHASE_COUNT));
}

static void test_section_holds_every_pack_in_order(void)
{
    /* five descriptors from three object files, in link order; they run
       in their own order */
    TEST_ASSERT_EQUAL(5, ext_manager_count());
    TEST_ASSERT_EQUAL_STRING("t_first", ext_manager_name(0));
    TEST_ASSERT_EQUAL_STRING("t_fail", ext_manager_name(1));
    TEST_ASSERT_EQUAL_STRING("ext_hello_b", ext_manager_name(2));
    TEST_ASSERT_EQUAL_STRING("ext_hello_a", ext_manager_name(3));
    TEST_ASSERT_EQUAL_STRING("t_last", ext_manager_name(4));
    TEST_ASSERT_NULL(ext_manager_name(5));
}

static void test_boot_sequence_through_the_main_hooks(void)
{
    TEST_ASSERT_EQUAL(ESP_FAIL, ext_manager_init());
    TEST_ASSERT_EQUAL_STRING("t_first.init_early t_first.init t_fail.init "
                             "t_last.init ", g_trace);

    g_trace[0] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, ext_manager_init_late());
    TEST_ASSERT_EQUAL_STRING("t_first.init_late ", g_trace);

    g_trace[0] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, ext_manager_start());
    TEST_ASSERT_EQUAL(ESP_OK, ext_manager_start_late());
    TEST_ASSERT_EQUAL_STRING("t_first.start t_first.start_late "
                             "t_last.start_late ", g_trace);

    g_trace[0] = '\0';
    TEST_ASSERT_EQUAL(ESP_OK, ext_manager_stop());
    TEST_ASSERT_EQUAL_STRING("t_first.on_sleep t_last.on_sleep t_last.stop "
                             "t_first.stop ", g_trace);
}

void app_main(void)
{
    UNITY_BEGIN();
    RUN_TEST(test_build_sorts_by_order_then_name);
    RUN_TEST(test_build_leaves_out_empty_and_nameless);
    RUN_TEST(test_build_keeps_the_first_of_a_name);
    RUN_TEST(test_build_is_bounded);
    RUN_TEST(test_run_in_order_and_stop_in_reverse);
    RUN_TEST(test_failed_pack_gets_no_further_call);
    RUN_TEST(test_has_and_phase_names);
    RUN_TEST(test_section_holds_every_pack_in_order);
    RUN_TEST(test_boot_sequence_through_the_main_hooks);
    UNITY_END();
}
