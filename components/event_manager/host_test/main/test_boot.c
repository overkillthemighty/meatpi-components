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
 * @file test_boot.c
 * @brief The boot's leniency (2026-12-18): a rule naming nothing registered
 *        loads off with its problem, the others load; recovery mode holds
 *        every rule.
 */
#include <string.h>

#include "unity.h"

#include "event_manager_private.h"

static em_rule_t s_r[EM_RULES_MAX];
static int s_n;

static void parse(const char *json)
{
    char err[96] = "";
    cJSON *root = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(root);
    TEST_ASSERT_EQUAL(ESP_OK, em_rules_parse(root, s_r, EM_RULES_MAX, &s_n,
                                             err, sizeof(err)));
    cJSON_Delete(root);
}

static bool known_action(const char *a)
{
    return strcmp(a, "log.note") == 0;
}

static bool known_event(const char *e)
{
    return strcmp(e, "timer.tick") == 0;
}

static const char *THREE =
    "[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"log.note\"},"
    "{\"name\":\"b\",\"on\":\"timer.tick\",\"do\":\"roundtrip.ping\"},"
    "{\"name\":\"c\",\"on\":\"gone.ready\",\"do\":\"log.note\"}]";

static void test_boot_flags_unknown_names_and_keeps_the_rest(void)
{
    char why[160];

    parse(THREE);
    TEST_ASSERT_EQUAL_INT(3, s_n);
    TEST_ASSERT_EQUAL_INT(2, em_rules_flag_unknown(s_r, s_n, known_action,
                                                   known_event));
    TEST_ASSERT_TRUE(s_r[0].enabled);
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_OK, s_r[0].problem);
    TEST_ASSERT_FALSE(s_r[1].enabled);
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_UNKNOWN_ACTION, s_r[1].problem);
    TEST_ASSERT_FALSE(s_r[2].enabled);
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_UNKNOWN_EVENT, s_r[2].problem);

    em_rule_problem_text(&s_r[0], NULL, why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("", why);
    em_rule_problem_text(&s_r[1], NULL, why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("unknown action 'roundtrip.ping': no add-on or "
                             "component provides it, so the rule is off", why);
    em_rule_problem_text(&s_r[2], NULL, why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("unknown event 'gone.ready': nothing sends it now, "
                             "so the rule is off", why);
}

static void test_boot_null_lookups_find_everything(void)
{
    parse(THREE);
    TEST_ASSERT_EQUAL_INT(0, em_rules_flag_unknown(s_r, s_n, NULL, NULL));
    TEST_ASSERT_TRUE(s_r[1].enabled && s_r[2].enabled);
}

static void test_boot_a_fresh_parse_has_no_problem(void)
{
    parse(THREE);
    (void)em_rules_flag_unknown(s_r, s_n, known_action, known_event);
    parse(THREE); /* the next apply starts over */
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_OK, s_r[1].problem);
    TEST_ASSERT_TRUE(s_r[1].enabled);
}

static void test_boot_hold_all_keeps_own_problems(void)
{
    char why[160];

    parse("[{\"name\":\"a\",\"on\":\"timer.tick\",\"do\":\"log.note\"},"
          "{\"name\":\"b\",\"on\":\"timer.tick\",\"do\":\"x.y\"},"
          "{\"name\":\"c\",\"on\":\"timer.tick\",\"do\":\"log.note\","
          "\"enabled\":false}]");
    (void)em_rules_flag_unknown(s_r, s_n, known_action, NULL);
    /* a and nothing else was on */
    TEST_ASSERT_EQUAL_INT(1, em_rules_hold_all(s_r, s_n));

    for (int i = 0; i < s_n; i++)
    {
        TEST_ASSERT_FALSE(s_r[i].enabled);
    }

    TEST_ASSERT_EQUAL_UINT8(EM_RULE_HELD, s_r[0].problem);
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_UNKNOWN_ACTION, s_r[1].problem);
    TEST_ASSERT_EQUAL_UINT8(EM_RULE_HELD, s_r[2].problem);
    em_rule_problem_text(&s_r[0], "recovery mode", why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("held: recovery mode (clear recovery mode to run "
                             "the rules)", why);
    em_rule_problem_text(&s_r[0], NULL, why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("held: ? (clear recovery mode to run the rules)", why);
}

static void test_boot_problem_text_truncates(void)
{
    char tiny[8];

    parse(THREE);
    (void)em_rules_flag_unknown(s_r, s_n, known_action, known_event);
    memset(tiny, 0x55, sizeof(tiny));
    em_rule_problem_text(&s_r[1], NULL, tiny, 6);
    TEST_ASSERT_EQUAL_STRING("unkno", tiny);
    TEST_ASSERT_EQUAL_HEX8(0x55, tiny[6]);
}

static void test_boot_refused_text_names_the_action(void)
{
    char why[160];

    parse(THREE);
    s_r[0].problem = EM_RULE_REFUSED;
    em_rule_problem_text(&s_r[0], NULL, why, sizeof(why));
    TEST_ASSERT_EQUAL_STRING("'log.note' no longer takes its undo, asleep or "
                             "wake_car: remove them from the rule to turn it "
                             "on", why);
}

void run_boot_tests(void)
{
    RUN_TEST(test_boot_flags_unknown_names_and_keeps_the_rest);
    RUN_TEST(test_boot_null_lookups_find_everything);
    RUN_TEST(test_boot_a_fresh_parse_has_no_problem);
    RUN_TEST(test_boot_hold_all_keeps_own_problems);
    RUN_TEST(test_boot_problem_text_truncates);
    RUN_TEST(test_boot_refused_text_names_the_action);
}
