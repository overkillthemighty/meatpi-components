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
    return blm_scan_check(run, cache, cur, owner, p, out);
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
    RUN_TEST(test_scan_sentences);
    RUN_TEST(test_scan_error_codes);
    RUN_TEST(test_scan_units);
}
