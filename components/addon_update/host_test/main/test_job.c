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
 * @file test_job.c
 * @brief The install job's decisions (2026-12-30, from the review of the job):
 *        a check request while an install runs, a queued command taken while
 *        the service stops, the code of a job that cannot go on after the
 *        list was read again, what the download does after an attempt (an
 *        abort in the pause), the detail of a missing or wrong Content-Length,
 *        a refused list that leaves the last good one, and the code of an
 *        add-on that changed under the update.
 */
#include <stdio.h>
#include <string.h>

#include "addon_wca.h"
#include "test_fixture.h"

void test_job_check_request(void)
{
    /* no job: a check starts */
    TEST_ASSERT_EQUAL(ADU_CHECK_START, adu_check_request(false, false, false, false));
    TEST_ASSERT_EQUAL(ADU_CHECK_START, adu_check_request(false, true, true, false));

    /* a check running is joined */
    TEST_ASSERT_EQUAL(ADU_CHECK_JOIN, adu_check_request(true, false, true, false));

    /* an install job is busy in every state, its `checking` step included */
    TEST_ASSERT_EQUAL(ADU_CHECK_BUSY, adu_check_request(true, true, true, false));
    TEST_ASSERT_EQUAL(ADU_CHECK_BUSY, adu_check_request(true, true, false, false));

    /* a job that is not a check and not checking (cannot be, but) is busy */
    TEST_ASSERT_EQUAL(ADU_CHECK_BUSY, adu_check_request(true, false, false, false));
}

/* 2026-12-30: a check that waits in the queue is joined, never queued twice */
void test_job_check_request_queued(void)
{
    TEST_ASSERT_EQUAL(ADU_CHECK_JOIN_QUEUED, adu_check_request(false, false, false, true));
    /* a job that runs wins: an install is busy even with a check queued */
    TEST_ASSERT_EQUAL(ADU_CHECK_BUSY, adu_check_request(true, true, true, true));
    TEST_ASSERT_EQUAL(ADU_CHECK_JOIN, adu_check_request(true, false, true, true));
    TEST_ASSERT_EQUAL(ADU_CHECK_START, adu_check_request(false, false, false, false));
}

/* 2026-12-30: what the install job does right before it starts writing */
void test_job_install_start_decision(void)
{
    TEST_ASSERT_EQUAL(ADU_START_GO, adu_install_start_decision(false, false, false));
    TEST_ASSERT_EQUAL(ADU_START_STOP, adu_install_start_decision(true, false, false));
    TEST_ASSERT_EQUAL(ADU_START_RESTARTING, adu_install_start_decision(false, true, false));
    TEST_ASSERT_EQUAL(ADU_START_FIRMWARE, adu_install_start_decision(false, false, true));
    /* the order: stop, then a restart, then a firmware job */
    TEST_ASSERT_EQUAL(ADU_START_STOP, adu_install_start_decision(true, true, true));
    TEST_ASSERT_EQUAL(ADU_START_RESTARTING, adu_install_start_decision(false, true, true));
    TEST_ASSERT_EQUAL_STRING("the WiCAN is restarting: try again after it is back",
                             ADU_RESTARTING_DETAIL);
}

void test_job_stopped_cmd(void)
{
    /* an install taken while stopping ends its own job */
    TEST_ASSERT_TRUE(adu_stopped_cmd_ends_job(true, 7, true, true, 7));

    /* a check has no job to end */
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(false, 7, true, true, 7));
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(false, 7, false, false, 0));

    /* a command of another job (older, newer) ends nothing */
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(true, 6, true, true, 7));
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(true, 8, true, true, 7));

    /* the job is gone already, or is a check */
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(true, 7, false, true, 7));
    TEST_ASSERT_FALSE(adu_stopped_cmd_ends_job(true, 7, true, false, 7));
}

void test_job_resolve_failure_code(void)
{
    /* the add-on was uninstalled between the request and the job */
    TEST_ASSERT_EQUAL_STRING("unknown_addon", adu_resolve_failure_code(false, true, ""));
    TEST_ASSERT_EQUAL_STRING("unknown_addon",
                             adu_resolve_failure_code(false, false, "yanked"));
    TEST_ASSERT_EQUAL_STRING("unknown_addon", adu_resolve_failure_code(false, false, NULL));

    /* installed: the plan's own code */
    TEST_ASSERT_EQUAL_STRING("yanked", adu_resolve_failure_code(true, false, "yanked"));
    TEST_ASSERT_EQUAL_STRING("needs_firmware",
                             adu_resolve_failure_code(true, false, "needs_firmware"));

    /* installed, the plan fine but already there */
    TEST_ASSERT_EQUAL_STRING("up_to_date", adu_resolve_failure_code(true, true, ""));
    TEST_ASSERT_EQUAL_STRING("up_to_date", adu_resolve_failure_code(true, false, ""));
    TEST_ASSERT_EQUAL_STRING("up_to_date", adu_resolve_failure_code(true, false, NULL));

    /* the code has its sentence and its status */
    TEST_ASSERT_EQUAL(404, adu_code_status("unknown_addon"));
}

void test_job_attempt_next(void)
{
    /* a transport failure or a 5xx is asked again, until the last attempt */
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_RETRY, adu_attempt_next("fetch_failed", 1, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_RETRY, adu_attempt_next("http_503", 2, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("fetch_failed", 3, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("http_500", 4, 3, false));

    /* an abort or the sleep stop before the pause ends `aborted` ... */
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_ABORT, adu_attempt_next("fetch_failed", 1, 3, true));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_ABORT, adu_attempt_next("http_502", 2, 3, true));

    /* ... but on the last attempt the failure stands: there is no pause to cut */
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("fetch_failed", 3, 3, true));

    /* a final code stays itself whatever the stop flag says */
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("cert_expired", 1, 3, true));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("size_mismatch", 1, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("http_404", 1, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("aborted", 1, 3, true));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next("", 1, 3, false));
    TEST_ASSERT_EQUAL(ADU_ATTEMPT_DONE, adu_attempt_next(NULL, 1, 3, true));
}

void test_job_length_detail(void)
{
    char out[192];

    /* a chunked answer sends no size: said plainly, never "-1 bytes" */
    adu_length_detail(-1, 71680U, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("the server did not send the size of the package, "
                             "the release list says 71680 bytes", out);
    TEST_ASSERT_NULL(strstr(out, "-1"));

    adu_length_detail(-5, 1U, out, sizeof(out));
    TEST_ASSERT_NULL(strstr(out, "-5"));

    /* another size */
    adu_length_detail(71681, 71680U, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("the server says 71681 bytes, the release list says 71680", out);
    adu_length_detail(0, 71680U, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING("the server says 0 bytes, the release list says 71680", out);
    adu_length_detail(5000000000LL, 204800U, out, sizeof(out));
    TEST_ASSERT_EQUAL_STRING(
        "the server says 5000000000 bytes, the release list says 204800", out);

    /* a small buffer is cut, never overrun */
    char small[16];

    memset(small, 'x', sizeof(small));
    adu_length_detail(-1, 71680U, small, 8);
    TEST_ASSERT_EQUAL(7, strlen(small));
    TEST_ASSERT_EQUAL_CHAR('x', small[8]);
}

void test_job_list_replace(void)
{
    static adu_list_t held;
    static adu_list_t scratch;
    char why[48];
    static const char GOOD[] = LIST("wican_pro",
        ADDON("a", REL("1.0.0", "stable", "6.0.0", "false", NO_PERMS, "")));
    static const char OTHER[] = LIST("wican_pro",
        ADDON("b", REL("2.0.0", "stable", "6.0.0", "false", NO_PERMS, "")) ","
        ADDON("c", REL("3.0.0", "stable", "6.0.0", "false", NO_PERMS, "")));

    memset(&held, 0, sizeof(held));
    memset(&scratch, 0, sizeof(scratch));

    /* nothing held, a refused list: still nothing */
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, adu_list_replace(&held, &scratch,
        "{\"schema\":2}", 13, "wican_pro", why, sizeof(why)));
    TEST_ASSERT_EQUAL(0, held.n_addons);

    /* a good list is taken */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, adu_list_replace(&held, &scratch, GOOD, strlen(GOOD),
                                                     "wican_pro", why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, held.n_addons);
    TEST_ASSERT_NOT_NULL(adu_list_find(&held, "a"));

    /* each refusal leaves the good one as it was */
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, adu_list_replace(&held, &scratch,
        "{\"schema\":2}", 13, "wican_pro", why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, held.n_addons);
    TEST_ASSERT_NOT_NULL(adu_list_find(&held, "a"));
    TEST_ASSERT_EQUAL(ADU_PARSE_WRONG_DEVICE, adu_list_replace(&held, &scratch, OTHER,
        strlen(OTHER), "wican_other", why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, held.n_addons);
    TEST_ASSERT_NOT_NULL(adu_list_find(&held, "a"));
    TEST_ASSERT_NULL(adu_list_find(&held, "b"));
    TEST_ASSERT_EQUAL(ADU_PARSE_INVALID, adu_list_replace(&held, &scratch, "", 0,
                                                          "wican_pro", why, sizeof(why)));
    TEST_ASSERT_EQUAL(1, held.n_addons);

    /* the next good list replaces it whole */
    TEST_ASSERT_EQUAL(ADU_PARSE_OK, adu_list_replace(&held, &scratch, OTHER, strlen(OTHER),
                                                     "wican_pro", why, sizeof(why)));
    TEST_ASSERT_EQUAL(2, held.n_addons);
    TEST_ASSERT_NULL(adu_list_find(&held, "a"));
    TEST_ASSERT_NOT_NULL(adu_list_find(&held, "c"));
}

void test_job_changed_code(void)
{
    char sentence[192];

    /* addon_manager's 409 for an add-on that is another version now */
    snprintf(sentence, sizeof(sentence), ADDON_WCA_FMT_CHANGED, "0.1.4", "0.1.5");
    TEST_ASSERT_EQUAL_STRING("changed", adu_install_refusal_code(sentence));
    snprintf(sentence, sizeof(sentence), ADDON_WCA_FMT_CHANGED, "0.1.4", "none");
    TEST_ASSERT_EQUAL_STRING("changed", adu_install_refusal_code(sentence));

    /* other refusals keep their codes */
    TEST_ASSERT_EQUAL_STRING("install_refused",
                             adu_install_refusal_code("the add-on changed"));
    TEST_ASSERT_EQUAL_STRING("install_refused",
                             adu_install_refusal_code(ADDON_WCA_ERR_BUSY));

    TEST_ASSERT_EQUAL_STRING("the add-on was changed by something else while the update "
                             "was fetched: nothing was overwritten",
                             adu_code_text("changed"));
    TEST_ASSERT_EQUAL(409, adu_code_status("changed"));
}
