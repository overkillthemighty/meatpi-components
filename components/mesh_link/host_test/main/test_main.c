/**
 * @file test_main.c
 * @brief mesh_link host suite runner.
 */
#include "unity.h"

void run_pb_tests(void);
void run_auth_tests(void);
void run_chal_tests(void);
void run_chal_tests_2(void);
void run_report_tests(void);
void run_report_tests_2(void);
void run_pki_tests(void);
void run_nodecfg_tests(void);
void run_fuzz_tests(void);
void run_migrate_tests(void);

void setUp(void)
{
}

void tearDown(void)
{
}

void app_main(void)
{
    UNITY_BEGIN();
    run_pb_tests();
    run_auth_tests();
    run_chal_tests();
    run_chal_tests_2();
    run_report_tests();
    run_report_tests_2();
    run_pki_tests();
    run_nodecfg_tests();
    run_fuzz_tests();
    run_migrate_tests();
    UNITY_END();
}
