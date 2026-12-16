/**
 * @file test_park_back.c
 * @brief The park giving the chip back to a command that waited for its
 *        monitor to end (autopid_park_back.c, 2026-12-15): each way a
 *        session or a filter's window ends has the chip home (`ATCAF1`, the
 *        car's bus) BEFORE the keep ends; the keep that ran out stops the
 *        rest; a waiting command ends a poller's window and the park's
 *        listen. The steps are recorded: C = ATCAF1, L = the chip home, A =
 *        what is owed left to the next pass, R = the keep ends.
 */
#include <string.h>

#include "unity.h"

#include "autopid_park.h"
#include "autopid_transport.h"

static char s_log[16];
static bool s_away;
static bool s_waiting;
static int  s_lapse_after; /* the keep runs out after this many steps */

static void note(char c)
{
    size_t n = strlen(s_log);

    s_log[n] = c;
    s_log[n + 1] = '\0';
}

static bool f_away(void) { return s_away; }
static bool f_waiting(void) { return s_waiting; }
static bool f_lapsed(void)
{
    return s_lapse_after >= 0 && (int)strlen(s_log) >= s_lapse_after;
}
static void f_caf1(void) { note('C'); }
static void f_leave(void) { note('L'); }
static void f_abandon(void) { note('A'); }
static void f_restored(void) { note('R'); }

static const ap_park_back_ops_t OPS =
{
    .away = f_away, .waiting = f_waiting, .lapsed = f_lapsed,
    .caf1 = f_caf1, .leave = f_leave, .abandon = f_abandon,
    .restored = f_restored,
};

static void run(bool away, bool waiting, int lapse_after, bool caf1_sent,
                bool home, const char *want)
{
    s_log[0] = '\0';
    s_away = away;
    s_waiting = waiting;
    s_lapse_after = lapse_after;
    ap_park_back_run(&OPS, caf1_sent, home);
    TEST_ASSERT_EQUAL_STRING(want, s_log);
}

static void test_back_every_end_has_the_chip_home_before_the_keep_ends(void)
{
    /* a normal end: ATCAF1 went out in the close; away, a command waits */
    run(true, true, -1, true, false, "LR");
    /* an app's byte stopped the monitor: no ATCAF1 in the close */
    run(true, true, -1, false, false, "CLR");
    /* a start that failed after its monitor claim (open_failed sent it) */
    run(true, true, -1, true, false, "LR");
    /* the hand-over to an app: home even with nobody waiting, inside the
       keep (the hand-over's own leave is no later step any more) */
    run(true, false, -1, true, true, "LR");
    /* the filter's window ends the same way */
    run(true, true, -1, true, false, "LR");

    /* nobody waits and it is no hand-over: the poller takes it home */
    run(true, false, -1, true, false, "R");
    /* already home: nothing to do but end the keep */
    run(false, true, -1, false, false, "R");
}

static void test_back_a_keep_that_ran_out_stops_the_rest(void)
{
    /* out before anything: nothing sent behind the claim that has the chip
       (the keep's end is harmless) */
    run(true, true, 0, false, false, "AR");
    /* out after ATCAF1: the way home is left to the next pass */
    run(true, true, 1, false, false, "CAR");
    /* out in time: all of it */
    run(true, true, 2, false, false, "CLR");
}

/* the fake transport behind ap_be() */
static uint8_t s_count;

static uint8_t f_count(void) { return s_count; }

static ap_transport_t s_be;

const ap_transport_t *ap_be(void)
{
    return &s_be;
}

static void test_back_a_waiting_command_ends_what_listens(void)
{
    memset(&s_be, 0, sizeof(s_be));
    s_count = 0;

    /* no such notion: never waits */
    TEST_ASSERT_FALSE(ap_park_command_waits());
    s_be.waiters = f_count;
    TEST_ASSERT_FALSE(ap_park_command_waits());
    TEST_ASSERT_FALSE(ap_window_ends_for_command(true));

    /* the park's listen reads this in every slice and returns */
    s_count = 1;
    TEST_ASSERT_TRUE(ap_park_command_waits());

    /* the poller's own window ends; a test's window, the user's call, not */
    TEST_ASSERT_TRUE(ap_window_ends_for_command(true));
    TEST_ASSERT_FALSE(ap_window_ends_for_command(false));
    s_count = 0;
    TEST_ASSERT_FALSE(ap_window_ends_for_command(true));
}

void run_park_back_tests(void)
{
    RUN_TEST(test_back_every_end_has_the_chip_home_before_the_keep_ends);
    RUN_TEST(test_back_a_keep_that_ran_out_stops_the_rest);
    RUN_TEST(test_back_a_waiting_command_ends_what_listens);
}
