/**
 * @file test_migrate.c
 * @brief mesh_link settings migration v1 -> v2 (2026-12-10): the stricter v2
 *        rules must not make a stored v1 document fail validation (which
 *        would throw the whole section back to the defaults).
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "cJSON.h"

#include "mesh_link_migrate.h"

static char s_dropped[4][16];
static int s_n_dropped;

static void note_dropped(const char *name)
{
    if (s_n_dropped < 4)
    {
        snprintf(s_dropped[s_n_dropped], sizeof(s_dropped[0]), "%s", name);
    }
    s_n_dropped++;
}

static cJSON *run(const char *json, uint32_t from)
{
    cJSON *d = cJSON_Parse(json);

    TEST_ASSERT_NOT_NULL(d);
    s_n_dropped = 0;
    TEST_ASSERT_TRUE(ml_settings_migrate_doc(from, d, note_dropped));
    return d;
}

#define KEY64 "00112233445566778899aabbccddeeff00112233445566778899aabbccddeeff"

static void test_keyless_items_are_dropped_keyed_kept(void)
{
    cJSON *d = run("{\"enabled\":true,\"require_pki\":true,\"report\":\"A/1\","
                   "\"allow\":["
                   "{\"name\":\"user\",\"node\":\"!1a2b3c9c\",\"key\":\"" KEY64 "\"},"
                   "{\"name\":\"ha\",\"node\":\"!3e4f5038\",\"key\":\"\"},"
                   "{\"name\":\"nokey\",\"node\":\"!2c3d4e5f\"}]}", 1);
    cJSON *allow = cJSON_GetObjectItem(d, "allow");

    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(allow));
    TEST_ASSERT_EQUAL_STRING("user",
        cJSON_GetObjectItem(cJSON_GetArrayItem(allow, 0), "name")->valuestring);
    TEST_ASSERT_EQUAL_INT(2, s_n_dropped);
    TEST_ASSERT_EQUAL_STRING("ha", s_dropped[0]);
    TEST_ASSERT_EQUAL_STRING("nokey", s_dropped[1]);
    /* the rest of the document is kept */
    TEST_ASSERT_TRUE(cJSON_IsTrue(cJSON_GetObjectItem(d, "enabled")));
    TEST_ASSERT_EQUAL_STRING("A/1", cJSON_GetObjectItem(d, "report")->valuestring);
    cJSON_Delete(d);
}

static void test_require_pki_absent_means_on(void)
{
    cJSON *d = run("{\"allow\":[{\"name\":\"ha\",\"node\":\"!3e4f5038\","
                   "\"key\":\"\"}]}", 1);

    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    TEST_ASSERT_EQUAL_INT(1, s_n_dropped);
    cJSON_Delete(d);
}

static void test_require_pki_off_keeps_keyless(void)
{
    cJSON *d = run("{\"require_pki\":false,\"allow\":[{\"name\":\"ha\","
                   "\"node\":\"!3e4f5038\",\"key\":\"\"}]}", 1);

    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    TEST_ASSERT_EQUAL_INT(0, s_n_dropped);
    cJSON_Delete(d);
}

static void test_heartbeat_is_clamped_to_600(void)
{
    cJSON *d = run("{\"heartbeat_s\":900}", 1);
    TEST_ASSERT_EQUAL_INT(600, cJSON_GetObjectItem(d, "heartbeat_s")->valueint);
    cJSON_Delete(d);

    d = run("{\"heartbeat_s\":601}", 1);
    TEST_ASSERT_EQUAL_INT(600, cJSON_GetObjectItem(d, "heartbeat_s")->valueint);
    cJSON_Delete(d);

    d = run("{\"heartbeat_s\":600}", 1);
    TEST_ASSERT_EQUAL_INT(600, cJSON_GetObjectItem(d, "heartbeat_s")->valueint);
    cJSON_Delete(d);

    d = run("{\"heartbeat_s\":300}", 1);
    TEST_ASSERT_EQUAL_INT(300, cJSON_GetObjectItem(d, "heartbeat_s")->valueint);
    cJSON_Delete(d);
}

static void test_documents_without_the_keys(void)
{
    cJSON *d = run("{}", 1);                 /* nothing to do, nothing added */
    TEST_ASSERT_NULL(cJSON_GetObjectItem(d, "heartbeat_s"));
    TEST_ASSERT_NULL(cJSON_GetObjectItem(d, "allow"));
    cJSON_Delete(d);

    d = run("{\"allow\":[],\"heartbeat_s\":\"x\"}", 1);   /* not a number: left */
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    cJSON_Delete(d);

    d = run("{\"allow\":[\"junk\",{\"name\":\"ha\",\"node\":\"1\",\"key\":\"\"}]}", 1);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    cJSON_Delete(d);
}

static void test_current_version_and_bad_input_untouched(void)
{
    cJSON *d = run("{\"heartbeat_s\":900,\"allow\":[{\"name\":\"ha\","
                   "\"node\":\"1\",\"key\":\"\"}]}", ML_SETTINGS_VERSION);

    TEST_ASSERT_EQUAL_INT(900, cJSON_GetObjectItem(d, "heartbeat_s")->valueint);
    TEST_ASSERT_EQUAL_INT(1, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    cJSON_Delete(d);

    TEST_ASSERT_FALSE(ml_settings_migrate_doc(1, NULL, NULL));
    cJSON *arr = cJSON_Parse("[1]");
    TEST_ASSERT_FALSE(ml_settings_migrate_doc(1, arr, NULL));
    cJSON_Delete(arr);

    /* a NULL callback is fine */
    d = cJSON_Parse("{\"allow\":[{\"name\":\"ha\",\"key\":\"\"}]}");
    TEST_ASSERT_TRUE(ml_settings_migrate_doc(1, d, NULL));
    TEST_ASSERT_EQUAL_INT(0, cJSON_GetArraySize(cJSON_GetObjectItem(d, "allow")));
    cJSON_Delete(d);
}

void run_migrate_tests(void)
{
    RUN_TEST(test_keyless_items_are_dropped_keyed_kept);
    RUN_TEST(test_require_pki_absent_means_on);
    RUN_TEST(test_require_pki_off_keeps_keyless);
    RUN_TEST(test_heartbeat_is_clamped_to_600);
    RUN_TEST(test_documents_without_the_keys);
    RUN_TEST(test_current_version_and_bad_input_untouched);
}
