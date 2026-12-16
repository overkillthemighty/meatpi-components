/**
 * @file test_park_back.c
 * @brief The park giving the chip back to a command that waited for its
 *        monitor to end, and the order of a session's start
 *        (autopid_park_back.c, 2026-12-15). Every end of a session or of a
 *        filter's window has the chip home (`ATCAF1`, the car's bus) inside
 *        the restore's hold, which ends last; an app's byte means nothing
 *        of ours follows it; every failure of a start ends the setup's hold
 *        once; a waiting command ends the park's listen and a poller's
 *        window. The steps are recorded: C = ATCAF1, L = the chip home, R =
 *        the restore's hold ends.
 */
#include <string.h>

#include "unity.h"

#include "autopid_park.h"
#include "autopid_transport.h"

static char s_log[24];
static bool s_away;
static bool s_waiting;

static void note(char c)
{
    size_t n = strlen(s_log);

    s_log[n] = c;
    s_log[n + 1] = '\0';
}

static bool f_away(void) { return s_away; }
static bool f_waiting(void) { return s_waiting; }
static void f_caf1(void) { note('C'); }
static void f_leave(void) { note('L'); }
static void f_restored(void) { note('R'); }

static const ap_park_back_ops_t OPS =
{
    .away = f_away, .waiting = f_waiting, .caf1 = f_caf1, .leave = f_leave,
    .restored = f_restored,
};

static void run(bool away, bool waiting, bool caf1_sent, bool home,
                bool client, const char *want)
{
    s_log[0] = '\0';
    s_away = away;
    s_waiting = waiting;
    ap_park_back_run(&OPS, caf1_sent, home, client);
    TEST_ASSERT_EQUAL_STRING(want, s_log);
}

static void test_back_every_end_has_the_chip_home_before_the_hold_ends(void)
{
    /* a park's end: ATCAF1 went out in the close; home whether a command
       waits or not (one that comes a moment later finds the chip home) */
    run(true, true, true, true, false, "LR");
    run(true, false, true, true, false, "LR");
    /* a start that failed after its monitor: open_failed sent ATCAF1 */
    run(true, true, true, true, false, "LR");
    /* the close's ATCAF1 did not go: it goes now, before the way home */
    run(true, true, false, true, false, "CLR");
    /* the hand-over to an app: the way home is inside the hold */
    run(true, false, true, true, false, "LR");

    /* a filter's window: home only for a command that waits */
    run(true, true, true, false, false, "LR");
    run(true, false, true, false, false, "R");
    /* already home: nothing but the end of the hold */
    run(false, true, false, true, false, "R");
}

static void test_back_an_apps_byte_is_followed_by_nothing(void)
{
    /* an app's byte stopped the monitor: no ATCAF1 and no way home, a
       command waiting or not; the hold ends and the chip is as the app
       left it (the baseline restore owes it, AP_SETS_RAW) */
    run(true, true, false, true, true, "R");
    run(true, false, false, true, true, "R");
    run(true, true, false, false, true, "R");
}

/* a start with the failing step named: -1 = none */
static int  s_fail;
static char s_open_log[24];

static void onote(char c)
{
    size_t n = strlen(s_open_log);

    s_open_log[n] = c;
    s_open_log[n + 1] = '\0';
}

static esp_err_t o_txn(void)
{
    onote('T');
    return (s_fail == 0) ? ESP_FAIL : ESP_OK;
}

static bool o_setup(void)
{
    onote('S');
    return s_fail != 1;
}

static esp_err_t o_mon(bool yields)
{
    onote(yields ? 'M' : 'm');
    return (s_fail == 2) ? ESP_FAIL : ESP_OK;
}

static esp_err_t o_sub(void)
{
    onote('B');
    return (s_fail == 3) ? ESP_FAIL : ESP_OK;
}

static esp_err_t o_atma(void)
{
    onote('A');
    return (s_fail == 4) ? ESP_FAIL : ESP_OK;
}

static void o_unsub(void) { onote('U'); }
static void o_end(void) { onote('E'); }
static void o_failed(void) { onote('F'); }

static const ap_park_open_ops_t OPEN_OPS =
{
    .txn_begin = o_txn, .setup = o_setup, .to_monitor = o_mon,
    .subscribe = o_sub, .atma = o_atma, .unsubscribe = o_unsub,
    .monitor_end = o_end, .failed = o_failed,
};

static void start(int fail, bool yields, bool want_ok, const char *want)
{
    s_open_log[0] = '\0';
    s_fail = fail;
    TEST_ASSERT_EQUAL(want_ok, ap_park_open_run(&OPEN_OPS, yields));
    TEST_ASSERT_EQUAL_STRING(want, s_open_log);
}

static void test_open_every_failure_ends_the_hold_once(void)
{
    /* the whole start: hold, setup, the hold becomes the (marked) monitor,
       subscribe, ATMA; nothing is ended, the session runs */
    start(-1, true, true, "TSMBA");
    start(-1, false, true, "TSmBA"); /* a job's listen: not marked */

    /* no hold: nothing changed on the chip, nothing to undo */
    start(0, true, false, "T");
    /* the setup failed under the hold: failed() restores and ends it */
    start(1, true, false, "TSF");
    /* the hold could not become the monitor: the same */
    start(2, true, false, "TSMF");
    /* subscribe failed behind the monitor: its end is the restore (a hold),
       then failed() restores and ends it: one end of the hold */
    start(3, true, false, "TSMBEF");
    /* ATMA failed: unsubscribe first, then the same */
    start(4, true, false, "TSMBAUEF");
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
    RUN_TEST(test_back_every_end_has_the_chip_home_before_the_hold_ends);
    RUN_TEST(test_back_an_apps_byte_is_followed_by_nothing);
    RUN_TEST(test_open_every_failure_ends_the_hold_once);
    RUN_TEST(test_back_a_waiting_command_ends_what_listens);
}
