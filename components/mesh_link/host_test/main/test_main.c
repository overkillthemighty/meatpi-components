/**
 * @file test_main.c
 * @brief mesh_link host suite runner.
 */
#include "unity.h"

void run_pb_tests(void);
void run_auth_tests(void);
void run_report_tests(void);
void run_report_tests_2(void);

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
    run_report_tests();
    run_report_tests_2();
    UNITY_END();
}
