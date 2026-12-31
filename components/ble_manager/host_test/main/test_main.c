/** Unity runner for the ble_manager host suite (pure pack/ident layer). */
#include "unity.h"

void setUp(void)
{
}

void tearDown(void)
{
}

extern void run_pack_tests(void);
extern void run_ram_tests(void);
extern void run_diag_tests(void);
extern void run_pairguard_tests(void);
extern void run_scan_tests(void);
extern void run_central_tests(void);
extern void run_central_data_tests(void);
extern void run_central_disc_tests(void);

void app_main(void)
{
    UNITY_BEGIN();
    run_pack_tests();
    run_ram_tests();
    run_diag_tests();
    run_pairguard_tests();
    run_scan_tests();
    run_central_tests();
    run_central_data_tests();
    run_central_disc_tests();
    UNITY_END();
}
