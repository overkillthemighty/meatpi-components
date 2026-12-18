/**
 * @file test_stored.c
 * @brief Host tests (2026-12-18): the stored sections listed and removed,
 *        and the optional on_stored repair of what is stored at boot.
 */
#include <string.h>

#include "unity.h"
#include "settings_manager.h"
#include "test_storage_stub.h"

static const char *SCHEMA =
"{"
  "\"type\":\"object\","
  "\"properties\":{"
    "\"rate\":{\"type\":\"integer\",\"minimum\":1,\"maximum\":100,\"default\":50},"
    "\"tag\": {\"type\":\"string\",\"default\":\"x\"}"
  "}"
"}";

static cJSON *s_applied;
static int s_hook_calls;

static esp_err_t on_apply(const cJSON *settings)
{
    cJSON_Delete(s_applied);
    s_applied = cJSON_Duplicate(settings, true);
    return ESP_OK;
}

/* drops every key but rate and tag, puts a rate out of range back to 50 */
static int on_stored(const char *name, cJSON *stored)
{
    int n = 0;

    (void)name;
    s_hook_calls++;

    for (cJSON *it = stored->child; it != NULL;)
    {
        cJSON *next = it->next;

        if (strcmp(it->string, "rate") != 0 && strcmp(it->string, "tag") != 0)
        {
            cJSON_DeleteItemFromObjectCaseSensitive(stored, it->string);
            n++;
        }

        it = next;
    }

    cJSON *rate = cJSON_GetObjectItemCaseSensitive(stored, "rate");

    if (cJSON_IsNumber(rate) && (rate->valuedouble < 1 || rate->valuedouble > 100))
    {
        cJSON_SetNumberValue(rate, 50);
        n++;
    }

    return n;
}

static void fixture(bool hook)
{
    sm_stub_reset();
    cJSON_Delete(s_applied);
    s_applied = NULL;
    s_hook_calls = 0;
    settings_manager_stop();
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_init());

    settings_descriptor_t d =
    {
        .name = "comp", .version = 1, .schema = SCHEMA,
        .on_apply = on_apply, .on_stored = hook ? on_stored : NULL,
    };

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_register(&d));
}

void test_stored_list_and_remove_of_an_unregistered_section(void)
{
    settings_stored_t out[8];

    fixture(false);
    sm_stub_put("addon_hello", 1, "{\"interval_s\":1}");
    sm_stub_put("addon_other", 1, "{}");
    sm_stub_put("net", 1, "{}");

    TEST_ASSERT_EQUAL(2, settings_manager_stored_list("addon_", out, 8));
    TEST_ASSERT_EQUAL_STRING("addon_hello", out[0].name);
    TEST_ASSERT_TRUE(out[0].bytes > 0);
    TEST_ASSERT_EQUAL(3, settings_manager_stored_list(NULL, out, 8));
    TEST_ASSERT_EQUAL(1, settings_manager_stored_list("", out, 1));

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_stored_remove("addon_hello"));
    TEST_ASSERT_EQUAL(1, settings_manager_stored_list("addon_", out, 8));
    TEST_ASSERT_EQUAL_STRING("addon_other", out[0].name);
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_FOUND,
                      settings_manager_stored_remove("addon_hello"));
}

void test_stored_remove_refuses_a_bad_name(void)
{
    fixture(false);
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, settings_manager_stored_remove(NULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, settings_manager_stored_remove(""));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      settings_manager_stored_remove("../x"));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, settings_manager_stored_remove("A"));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG,
                      settings_manager_stored_remove(
                          "abcdefghijklmnopqrstuvwxyz0123456")); /* 33 */
}

void test_stored_remove_of_a_registered_section_resets_it(void)
{
    fixture(false);
    sm_stub_put("comp", 1, "{\"rate\":7,\"tag\":\"mine\"}");
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_stored_remove("comp"));
    TEST_ASSERT_NULL(sm_stub_read("comp", NULL));

    cJSON *now = NULL;

    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_get("comp", &now));
    TEST_ASSERT_EQUAL(50, cJSON_GetObjectItemCaseSensitive(now, "rate")->valueint);
    cJSON_Delete(now);
    /* what it ran with at boot is untouched: a reboot is pending */
    TEST_ASSERT_EQUAL(7, cJSON_GetObjectItemCaseSensitive(s_applied, "rate")->valueint);
    TEST_ASSERT_TRUE(settings_manager_is_pending_reboot("comp"));
}

void test_without_on_stored_a_bad_value_resets_the_whole_section(void)
{
    fixture(false);
    sm_stub_put("comp", 1, "{\"rate\":500,\"tag\":\"mine\",\"junk\":1}");
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    TEST_ASSERT_EQUAL(50, cJSON_GetObjectItemCaseSensitive(s_applied, "rate")->valueint);
    TEST_ASSERT_EQUAL_STRING("x", cJSON_GetObjectItemCaseSensitive(s_applied, "tag")->valuestring);
}

void test_without_on_stored_an_unknown_key_is_kept(void)
{
    fixture(false);
    sm_stub_put("comp", 1, "{\"rate\":5,\"tag\":\"mine\",\"junk\":1}");
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());
    TEST_ASSERT_NOT_NULL(cJSON_GetObjectItemCaseSensitive(s_applied, "junk"));
}

void test_on_stored_repairs_one_item_and_persists(void)
{
    fixture(true);
    sm_stub_put("comp", 1, "{\"rate\":500,\"tag\":\"mine\",\"junk\":1}");
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());

    TEST_ASSERT_EQUAL(1, s_hook_calls);
    TEST_ASSERT_EQUAL(50, cJSON_GetObjectItemCaseSensitive(s_applied, "rate")->valueint);
    TEST_ASSERT_EQUAL_STRING(
        "mine", cJSON_GetObjectItemCaseSensitive(s_applied, "tag")->valuestring);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(s_applied, "junk"));

    cJSON *disk = sm_stub_read("comp", NULL);

    TEST_ASSERT_NOT_NULL(disk);
    TEST_ASSERT_NULL(cJSON_GetObjectItemCaseSensitive(disk, "junk"));
    TEST_ASSERT_EQUAL(1, sm_stub_save_count());
    cJSON_Delete(disk);
}

void test_on_stored_clean_data_is_not_rewritten_and_missing_is_not_called(void)
{
    fixture(true);
    sm_stub_put("comp", 1, "{\"rate\":5,\"tag\":\"mine\"}");
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());
    TEST_ASSERT_EQUAL(1, s_hook_calls);
    TEST_ASSERT_EQUAL(0, sm_stub_save_count());

    fixture(true);                      /* nothing stored */
    TEST_ASSERT_EQUAL(ESP_OK, settings_manager_start());
    TEST_ASSERT_EQUAL(0, s_hook_calls);
}
