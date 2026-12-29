/**
 * @file test_scan.c
 * @brief Host tests for the scan arbiter's pure judgement (2026-12-28): the
 *        defaults, the bounds of the interval and window, and every
 *        refusal with its exact sentence and error code.
 */
#include <string.h>

#include "unity.h"

#include "ble_manager_private.h"

#define RUN true
#define CACHE 100

static blm_scan_verdict_t check(bool run, uint16_t cache, const char *cur,
                                const char *owner,
                                const ble_manager_scan_params_t *p,
                                ble_manager_scan_params_t *out)
{
    return blm_scan_check(run, false, cache, cur, owner, p, out);
}

static void test_scan_defaults(void)
{
    ble_manager_scan_params_t r;

    memset(&r, 0xAA, sizeof(r));
    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "addon:a", NULL, &r));
    TEST_ASSERT_EQUAL(100, r.interval_ms);
    TEST_ASSERT_EQUAL(30, r.window_ms);
    TEST_ASSERT_FALSE(r.active);
    TEST_ASSERT_TRUE(r.dup_filter);

    ble_manager_scan_params_t z = { 0 };

    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, "", "addon:a", &z, &r));
    TEST_ASSERT_EQUAL(100, r.interval_ms);
    TEST_ASSERT_EQUAL(30, r.window_ms);
    TEST_ASSERT_FALSE(r.dup_filter);            /* what the caller said */

    /* a short interval takes a window as long as it */
    ble_manager_scan_params_t s = { .interval_ms = 20 };

    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "addon:a", &s, &r));
    TEST_ASSERT_EQUAL(20, r.window_ms);
}

static void test_scan_bounds(void)
{
    ble_manager_scan_params_t r;
    ble_manager_scan_params_t p = { .interval_ms = 20, .window_ms = 3 };

    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "o", &p, &r));
    p.interval_ms = 10240;
    p.window_ms = 10240;
    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "o", &p, &r));
    TEST_ASSERT_EQUAL(10240, r.window_ms);

    p.interval_ms = 19;
    p.window_ms = 3;
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, NULL, "o", &p, &r));
    p.interval_ms = 10241;
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, NULL, "o", &p, &r));
    p.interval_ms = 100;
    p.window_ms = 2;
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, NULL, "o", &p, &r));
    p.window_ms = 101;
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, NULL, "o", &p, &r));
    p.window_ms = 100;
    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "o", &p, &r));

    /* a window alone, past the default interval */
    ble_manager_scan_params_t w = { .window_ms = 150 };

    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, NULL, "o", &w, &r));
}

static void test_scan_refusals(void)
{
    ble_manager_scan_params_t r;
    ble_manager_scan_params_t act = { .active = true };

    TEST_ASSERT_EQUAL(BLM_SCAN_E_OFF, check(false, CACHE, NULL, "o", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PROFILE, check(RUN, 0, NULL, "o", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_ACTIVE, check(RUN, CACHE, NULL, "o", &act, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_BUSY, check(RUN, CACHE, "addon:b", "addon:a",
                                             NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_SELF, check(RUN, CACHE, "addon:a", "addon:a",
                                             NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_OWNER, check(RUN, CACHE, NULL, NULL, NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_OWNER, check(RUN, CACHE, NULL, "", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_OWNER,
                      check(RUN, CACHE, NULL, "addon:0123456789abcdef0123", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_OK, check(RUN, CACHE, NULL, "addon:0123456789abcde",
                                         NULL, &r));

    /* the order: Bluetooth off is told before the profile, before a bad
       window; the profile before the parameters; busy last */
    ble_manager_scan_params_t bad = { .interval_ms = 5 };

    TEST_ASSERT_EQUAL(BLM_SCAN_E_OFF, check(false, 0, "x", "o", &bad, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PROFILE, check(RUN, 0, "x", "o", &bad, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_PARAMS, check(RUN, CACHE, "x", "o", &bad, &r));
}

static void test_scan_stopping(void)
{
    ble_manager_scan_params_t r;

    /* the stack goes down: refused whatever else is fine; Bluetooth off is
       still told first, the owner's name before it */
    TEST_ASSERT_EQUAL(BLM_SCAN_E_STOPPING,
                      blm_scan_check(RUN, true, CACHE, NULL, "o", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_OFF,
                      blm_scan_check(false, true, CACHE, NULL, "o", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_OWNER,
                      blm_scan_check(RUN, true, CACHE, NULL, "", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_E_STOPPING,
                      blm_scan_check(RUN, true, CACHE, "x", "o", NULL, &r));
    TEST_ASSERT_EQUAL(BLM_SCAN_OK,
                      blm_scan_check(RUN, false, CACHE, NULL, "o", NULL, &r));
    TEST_ASSERT_EQUAL_STRING("Bluetooth is stopping",
                             blm_scan_sentence(BLM_SCAN_E_STOPPING));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_STOPPING));
}

static void test_scan_host_errors(void)
{
    char s[80];

    TEST_ASSERT_EQUAL_STRING("a scan is already running in the controller",
                             blm_scan_sentence(BLM_SCAN_E_ALREADY));
    TEST_ASSERT_EQUAL_STRING(
        "Bluetooth is busy (a connection is being set up): try again in a "
        "moment", blm_scan_sentence(BLM_SCAN_E_HOST_BUSY));
    blm_scan_other_sentence(-5, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("the scan could not start (NimBLE error -5)", s);
    blm_scan_other_sentence(519, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("the scan could not start (NimBLE error 519)", s);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_ALREADY));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_HOST_BUSY));
    TEST_ASSERT_EQUAL(ESP_FAIL, blm_scan_esp_err(BLM_SCAN_E_OTHER));
}

static void test_scan_generation_word(void)
{
    uint32_t w = 0;
    uint32_t out = 0;

    TEST_ASSERT_FALSE(blm_scan_word_on(w));

    /* scan 1 starts; its completion ends it once */
    w = blm_scan_word_start(w);
    TEST_ASSERT_TRUE(blm_scan_word_on(w));
    TEST_ASSERT_EQUAL(1, blm_scan_word_gen(w));
    TEST_ASSERT_TRUE(blm_scan_word_complete(w, 1, &out));
    TEST_ASSERT_FALSE(blm_scan_word_on(out));
    TEST_ASSERT_EQUAL(1, blm_scan_word_gen(out));
    TEST_ASSERT_FALSE(blm_scan_word_complete(out, 1, &out));   /* once */

    /* stopped, then scan 2: scan 1's late completion changes nothing */
    w = blm_scan_word_stop(w);
    TEST_ASSERT_FALSE(blm_scan_word_on(w));
    w = blm_scan_word_start(w);
    TEST_ASSERT_EQUAL(3, blm_scan_word_gen(w));
    TEST_ASSERT_FALSE(blm_scan_word_complete(w, 1, &out));
    TEST_ASSERT_FALSE(blm_scan_word_complete(w, 2, &out));
    TEST_ASSERT_TRUE(blm_scan_word_complete(w, 3, &out));

    /* a completion of a scan that was stopped is stale */
    w = blm_scan_word_stop(w);
    TEST_ASSERT_FALSE(blm_scan_word_complete(w, 3, &out));
}

static void test_scan_report_gate(void)
{
    uint32_t w = blm_scan_word_start(0);
    uint32_t g1 = blm_scan_word_gen(w);
    uint32_t out;

    TEST_ASSERT_TRUE(blm_scan_word_accepts(w, g1));

    /* ended by the controller or a host reset: a late report is dropped */
    TEST_ASSERT_TRUE(blm_scan_word_complete(w, g1, &out));
    TEST_ASSERT_FALSE(blm_scan_word_accepts(out, g1));

    /* stopped: dropped; a newer scan runs: the old one's reports still are */
    w = blm_scan_word_stop(w);
    TEST_ASSERT_FALSE(blm_scan_word_accepts(w, g1));
    w = blm_scan_word_start(w);
    TEST_ASSERT_FALSE(blm_scan_word_accepts(w, g1));
    TEST_ASSERT_TRUE(blm_scan_word_accepts(w, blm_scan_word_gen(w)));
}

static void test_scan_ext_reports(void)
{
    uint8_t t = 99;

    /* a legacy PDU keeps its own type, whatever its props say */
    TEST_ASSERT_EQUAL(BLM_RPT_OK, blm_ext_report(BLM_PROP_LEGACY | BLM_PROP_CONN |
                                                 BLM_PROP_SCAN, 0, 0, 31, &t));
    TEST_ASSERT_EQUAL(0, t);
    TEST_ASSERT_EQUAL(BLM_RPT_OK, blm_ext_report(BLM_PROP_LEGACY | BLM_PROP_SCAN,
                                                 0, 2, 20, &t));
    TEST_ASSERT_EQUAL(2, t);
    TEST_ASSERT_EQUAL(BLM_RPT_OK, blm_ext_report(BLM_PROP_LEGACY, 0, 3, 0, &t));
    TEST_ASSERT_EQUAL(3, t);
    TEST_ASSERT_EQUAL(BLM_RPT_OK, blm_ext_report(BLM_PROP_LEGACY | BLM_PROP_SCAN_RSP,
                                                 0, 4, 5, &t));
    TEST_ASSERT_EQUAL(4, t);

    /* the data is incomplete or truncated: dropped, whatever the length */
    TEST_ASSERT_EQUAL(BLM_RPT_INCOMPLETE,
                      blm_ext_report(BLM_PROP_LEGACY, 1, 0, 10, &t));
    TEST_ASSERT_EQUAL(BLM_RPT_INCOMPLETE,
                      blm_ext_report(BLM_PROP_LEGACY, 2, 0, 10, &t));
    TEST_ASSERT_EQUAL(BLM_RPT_INCOMPLETE, blm_ext_report(0, 1, 0, 100, &t));

    /* more than 31 bytes: dropped; 31 passes */
    TEST_ASSERT_EQUAL(BLM_RPT_TOO_LONG, blm_ext_report(0, 0, 0, 32, &t));
    TEST_ASSERT_EQUAL(BLM_RPT_TOO_LONG, blm_ext_report(BLM_PROP_LEGACY, 0, 0, 255, &t));
    TEST_ASSERT_EQUAL(BLM_RPT_OK, blm_ext_report(0, 0, 0, 31, &t));

    /* an extended PDU that is not legacy: the nearest legacy type */
    TEST_ASSERT_EQUAL(BLM_RPT_OK,
                      blm_ext_report(BLM_PROP_CONN | BLM_PROP_SCAN, 0, 9, 12, &t));
    TEST_ASSERT_EQUAL(0, t);
    blm_ext_report(BLM_PROP_CONN, 0, 9, 12, &t);
    TEST_ASSERT_EQUAL(3, t);
    blm_ext_report(BLM_PROP_SCAN, 0, 9, 12, &t);
    TEST_ASSERT_EQUAL(2, t);
    blm_ext_report(0, 0, 9, 12, &t);
    TEST_ASSERT_EQUAL(3, t);
    blm_ext_report(BLM_PROP_DIRECT | BLM_PROP_CONN, 0, 9, 12, &t);
    TEST_ASSERT_EQUAL(1, t);
    blm_ext_report(BLM_PROP_SCAN_RSP | BLM_PROP_SCAN, 0, 9, 12, &t);
    TEST_ASSERT_EQUAL(4, t);
}

static void test_scan_log_pace(void)
{
    int64_t last = 0;

    TEST_ASSERT_TRUE(blm_scan_log_due(&last, 5000));
    TEST_ASSERT_FALSE(blm_scan_log_due(&last, 5000));
    TEST_ASSERT_FALSE(blm_scan_log_due(&last, 14999));
    TEST_ASSERT_TRUE(blm_scan_log_due(&last, 15000));
    TEST_ASSERT_FALSE(blm_scan_log_due(&last, 16000));

    int64_t zero = 0;

    TEST_ASSERT_TRUE(blm_scan_log_due(&zero, 0));    /* the first at time 0 */
    TEST_ASSERT_FALSE(blm_scan_log_due(&zero, 100));
}

static void test_scan_restart_delay(void)
{
    uint32_t quick = 0;

    TEST_ASSERT_EQUAL_UINT32(20, blm_scan_restart_delay(&quick, 3600));  /* a long run */
    TEST_ASSERT_EQUAL_UINT32(0, quick);
    TEST_ASSERT_EQUAL_UINT32(40, blm_scan_restart_delay(&quick, 50));
    TEST_ASSERT_EQUAL_UINT32(80, blm_scan_restart_delay(&quick, 999));
    TEST_ASSERT_EQUAL_UINT32(160, blm_scan_restart_delay(&quick, 0));

    for (int i = 0; i < 40; i++)
    {
        (void)blm_scan_restart_delay(&quick, 10);
    }

    TEST_ASSERT_EQUAL_UINT32(2000, blm_scan_restart_delay(&quick, 10)); /* the cap */
    TEST_ASSERT_EQUAL_UINT32(20, blm_scan_restart_delay(&quick, 1000)); /* reset */
    TEST_ASSERT_EQUAL_UINT32(0, quick);
}

static void test_scan_sentences(void)
{
    TEST_ASSERT_EQUAL_STRING("Bluetooth is off (ble_manager.enabled)",
                             blm_scan_sentence(BLM_SCAN_E_OFF));
    TEST_ASSERT_EQUAL_STRING(
        "scanning needs the full or custom Bluetooth RAM profile with a scan "
        "cache (ble_manager.ble_ram_profile), then a restart",
        blm_scan_sentence(BLM_SCAN_E_PROFILE));
    TEST_ASSERT_EQUAL_STRING(
        "no free Bluetooth activity: a phone connection and advertising use "
        "them all", blm_scan_sentence(BLM_SCAN_E_NO_ACT));
    TEST_ASSERT_EQUAL_STRING("active scanning is not available: passive only",
                             blm_scan_sentence(BLM_SCAN_E_ACTIVE));
    TEST_ASSERT_EQUAL_STRING(
        "scan interval_ms must be 20..10240 and window_ms 3..interval_ms",
        blm_scan_sentence(BLM_SCAN_E_PARAMS));
    TEST_ASSERT_EQUAL_STRING(
        "another owner is scanning: one Bluetooth scan at a time",
        blm_scan_sentence(BLM_SCAN_E_BUSY));
    TEST_ASSERT_EQUAL_STRING("this owner is scanning already",
                             blm_scan_sentence(BLM_SCAN_E_SELF));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth scan needs an owner name",
                             blm_scan_sentence(BLM_SCAN_E_OWNER));
    TEST_ASSERT_EQUAL_STRING("Bluetooth is starting: try again in a moment",
                             blm_scan_sentence(BLM_SCAN_E_NOT_READY));
    TEST_ASSERT_EQUAL_STRING("", blm_scan_sentence(BLM_SCAN_OK));
}

static void test_scan_error_codes(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, blm_scan_esp_err(BLM_SCAN_OK));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_OFF));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_BUSY));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_scan_esp_err(BLM_SCAN_E_SELF));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE,
                      blm_scan_esp_err(BLM_SCAN_E_NOT_READY));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, blm_scan_esp_err(BLM_SCAN_E_PROFILE));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, blm_scan_esp_err(BLM_SCAN_E_ACTIVE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_scan_esp_err(BLM_SCAN_E_PARAMS));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_scan_esp_err(BLM_SCAN_E_OWNER));
    TEST_ASSERT_EQUAL(ESP_FAIL, blm_scan_esp_err(BLM_SCAN_E_NO_ACT));
}

static void test_scan_units(void)
{
    TEST_ASSERT_EQUAL(160, blm_scan_units(100));    /* 0.625 ms units */
    TEST_ASSERT_EQUAL(48, blm_scan_units(30));
    TEST_ASSERT_EQUAL(32, blm_scan_units(20));
    TEST_ASSERT_EQUAL(4, blm_scan_units(3));        /* 2.5 ms, the floor */
    TEST_ASSERT_EQUAL(16384, blm_scan_units(10240)); /* 0x4000, the ceiling */
}

void run_scan_tests(void)
{
    RUN_TEST(test_scan_defaults);
    RUN_TEST(test_scan_bounds);
    RUN_TEST(test_scan_refusals);
    RUN_TEST(test_scan_stopping);
    RUN_TEST(test_scan_host_errors);
    RUN_TEST(test_scan_generation_word);
    RUN_TEST(test_scan_report_gate);
    RUN_TEST(test_scan_ext_reports);
    RUN_TEST(test_scan_log_pace);
    RUN_TEST(test_scan_restart_delay);
    RUN_TEST(test_scan_sentences);
    RUN_TEST(test_scan_error_codes);
    RUN_TEST(test_scan_units);
}
