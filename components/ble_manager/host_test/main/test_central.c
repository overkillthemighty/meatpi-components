/**
 * @file test_central.c
 * @brief Host tests for the central's pure layer (2026-12-30), the judgement:
 *        every refusal of a connect and of a request with its exact sentence
 *        and error code, the bounds of the timeout, MTU, write length and
 *        queue, the words of a status, the host's numbers, the CCCD value and
 *        the UUID expansion. The queue, the cache, the plan and the scan's
 *        pause are test_central_data.c.
 */
#include <string.h>

#include "unity.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

#define FULL_ACT 6

static const ble_manager_peer_t PEER = { { 0xAA, 0xBB, 0xCC, 0xDD, 0xEE, 0xFF }, 0 };

static blm_cen_req_t good(void)
{
    blm_cen_req_t r =
    {
        .owner = "addon:ridgid", .peer = &PEER, .have_cb = true, .timeout_ms = 5000,
        .mtu = 247, .ready = true, .max_act = FULL_ACT,
    };

    return r;
}

static void test_central_connect_ok_and_bounds(void)
{
    blm_cen_req_t r = good();

    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));

    r.timeout_ms = 1000;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.timeout_ms = 10000;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.timeout_ms = 999;
    TEST_ASSERT_EQUAL(BLM_CEN_E_TIMEOUT, blm_cen_check_connect(&r));
    r.timeout_ms = 10001;
    TEST_ASSERT_EQUAL(BLM_CEN_E_TIMEOUT, blm_cen_check_connect(&r));
    r.timeout_ms = 0;
    TEST_ASSERT_EQUAL(BLM_CEN_E_TIMEOUT, blm_cen_check_connect(&r));
    r.timeout_ms = 5000;

    r.mtu = 23;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.mtu = 22;
    TEST_ASSERT_EQUAL(BLM_CEN_E_MTU, blm_cen_check_connect(&r));
    r.mtu = 248;
    TEST_ASSERT_EQUAL(BLM_CEN_E_MTU, blm_cen_check_connect(&r));
    r.mtu = 247;

    /* the owner: 23 characters fit the arbiter's 24 byte name, 24 do not */
    r.owner = "addon:0123456789abcde";
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.owner = "addon:0123456789abcdef0123";
    TEST_ASSERT_EQUAL(BLM_CEN_E_OWNER, blm_cen_check_connect(&r));
    r.owner = "";
    TEST_ASSERT_EQUAL(BLM_CEN_E_OWNER, blm_cen_check_connect(&r));
    r.owner = NULL;
    TEST_ASSERT_EQUAL(BLM_CEN_E_OWNER, blm_cen_check_connect(&r));
}

static void test_central_connect_arguments(void)
{
    blm_cen_req_t r = good();
    ble_manager_peer_t rnd = PEER;

    r.have_cb = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_CB, blm_cen_check_connect(&r));
    r.have_cb = true;
    r.peer = NULL;
    TEST_ASSERT_EQUAL(BLM_CEN_E_PEER, blm_cen_check_connect(&r));

    rnd.addr_type = 1;
    r.peer = &rnd;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    rnd.addr_type = 2;                  /* an identity type: not for a connect */
    TEST_ASSERT_EQUAL(BLM_CEN_E_ATYPE, blm_cen_check_connect(&r));
    rnd.addr_type = 255;
    TEST_ASSERT_EQUAL(BLM_CEN_E_ATYPE, blm_cen_check_connect(&r));
}

static void test_central_connect_state_refusals(void)
{
    blm_cen_req_t r = good();

    r.ready = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_OFF, blm_cen_check_connect(&r));
    r.ready = true;

    r.max_act = BLM_RAM_LEAN_MAX_ACT;       /* lean: two activities */
    TEST_ASSERT_EQUAL(BLM_CEN_E_PROFILE, blm_cen_check_connect(&r));
    r.max_act = 0;                          /* never applied */
    TEST_ASSERT_EQUAL(BLM_CEN_E_PROFILE, blm_cen_check_connect(&r));
    r.max_act = BLM_RAM_LEAN_MAX_ACT + 1;   /* a custom profile with room */
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.max_act = FULL_ACT;

    r.held = BLE_MANAGER_CENTRAL_MAX - 1;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_connect(&r));
    r.held = BLE_MANAGER_CENTRAL_MAX;
    TEST_ASSERT_EQUAL(BLM_CEN_E_FULL, blm_cen_check_connect(&r));
    r.held = 0;

    r.connecting = true;
    TEST_ASSERT_EQUAL(BLM_CEN_E_BUSY, blm_cen_check_connect(&r));
    r.connecting = false;

    r.same_addr = true;
    TEST_ASSERT_EQUAL(BLM_CEN_E_SAME, blm_cen_check_connect(&r));
}

static void test_central_connect_order(void)
{
    blm_cen_req_t r = good();

    /* everything wrong at once: told in the order of the header */
    r.owner = "";
    r.have_cb = false;
    r.peer = NULL;
    r.timeout_ms = 1;
    r.mtu = 1;
    r.ready = false;
    r.max_act = 2;
    r.same_addr = true;
    r.held = 2;
    r.connecting = true;
    TEST_ASSERT_EQUAL(BLM_CEN_E_OWNER, blm_cen_check_connect(&r));
    r.owner = "o";
    TEST_ASSERT_EQUAL(BLM_CEN_E_CB, blm_cen_check_connect(&r));
    r.have_cb = true;
    TEST_ASSERT_EQUAL(BLM_CEN_E_PEER, blm_cen_check_connect(&r));
    r.peer = &PEER;
    TEST_ASSERT_EQUAL(BLM_CEN_E_TIMEOUT, blm_cen_check_connect(&r));
    r.timeout_ms = 5000;
    TEST_ASSERT_EQUAL(BLM_CEN_E_MTU, blm_cen_check_connect(&r));
    r.mtu = 100;
    TEST_ASSERT_EQUAL(BLM_CEN_E_OFF, blm_cen_check_connect(&r));
    r.ready = true;
    TEST_ASSERT_EQUAL(BLM_CEN_E_PROFILE, blm_cen_check_connect(&r));
    r.max_act = FULL_ACT;
    TEST_ASSERT_EQUAL(BLM_CEN_E_SAME, blm_cen_check_connect(&r));
    r.same_addr = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_FULL, blm_cen_check_connect(&r));
    r.held = 1;
    TEST_ASSERT_EQUAL(BLM_CEN_E_BUSY, blm_cen_check_connect(&r));
}

static blm_cen_opreq_t op_ok(blm_op_kind_t kind)
{
    blm_cen_opreq_t r =
    {
        .link_open = true, .up = true, .uuids = true, .queued = 0, .kind = kind,
        .n = 0, .data_given = true, .response = true, .mtu = 247,
    };

    return r;
}

static void test_central_request_checks(void)
{
    blm_cen_opreq_t r = op_ok(BLM_OP_READ);

    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));

    r.link_open = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_LINK, blm_cen_check_op(&r));
    r.link_open = true;
    r.up = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_NOT_UP, blm_cen_check_op(&r));
    r.up = true;
    r.uuids = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_UUID, blm_cen_check_op(&r));
    r.uuids = true;

    /* the queue: 3 waiting take one more, 4 do not */
    r.queued = BLM_CEN_Q_MAX - 1;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));
    r.queued = BLM_CEN_Q_MAX;
    TEST_ASSERT_EQUAL(BLM_CEN_E_QUEUE, blm_cen_check_op(&r));
}

static void test_central_write_lengths(void)
{
    blm_cen_opreq_t r = op_ok(BLM_OP_WRITE);

    r.n = 512;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));        /* long write */
    r.n = 513;
    TEST_ASSERT_EQUAL(BLM_CEN_E_WLEN, blm_cen_check_op(&r));
    r.n = 1;
    r.data_given = false;
    TEST_ASSERT_EQUAL(BLM_CEN_E_WLEN, blm_cen_check_op(&r));
    r.n = 0;                                                    /* empty: no data needed */
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));

    /* without response: MTU-3 fits, one more does not (the ATT header) */
    r.data_given = true;
    r.response = false;
    r.mtu = 23;
    r.n = 20;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));
    r.n = 21;
    TEST_ASSERT_EQUAL(BLM_CEN_E_NRLEN, blm_cen_check_op(&r));
    r.mtu = 247;
    r.n = 244;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&r));
    r.n = 245;
    TEST_ASSERT_EQUAL(BLM_CEN_E_NRLEN, blm_cen_check_op(&r));

    /* a read or a subscribe carries no data: the length rules are a write's */
    blm_cen_opreq_t rd = op_ok(BLM_OP_READ);

    rd.n = 9999;
    rd.response = false;
    TEST_ASSERT_EQUAL(BLM_CEN_OK, blm_cen_check_op(&rd));

    /* the order: link, up, uuids, length, queue */
    r = op_ok(BLM_OP_WRITE);
    r.n = 600;
    r.queued = 4;
    TEST_ASSERT_EQUAL(BLM_CEN_E_WLEN, blm_cen_check_op(&r));
}

static void test_central_sentences(void)
{
    char s[96];

    TEST_ASSERT_EQUAL_STRING("a Bluetooth connection needs an owner name",
                             blm_cen_sentence(BLM_CEN_E_OWNER));
    TEST_ASSERT_EQUAL_STRING(
        "a Bluetooth connection needs an event callback and a link number to fill",
        blm_cen_sentence(BLM_CEN_E_CB));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth connection needs a device address",
                             blm_cen_sentence(BLM_CEN_E_PEER));
    TEST_ASSERT_EQUAL_STRING("the Bluetooth address type must be 0 (public) or 1 (random)",
                             blm_cen_sentence(BLM_CEN_E_ATYPE));
    TEST_ASSERT_EQUAL_STRING("connect timeout_ms must be 1000..10000",
                             blm_cen_sentence(BLM_CEN_E_TIMEOUT));
    TEST_ASSERT_EQUAL_STRING("connect mtu must be 23..247", blm_cen_sentence(BLM_CEN_E_MTU));
    TEST_ASSERT_EQUAL_STRING("Bluetooth is off or not ready", blm_cen_sentence(BLM_CEN_E_OFF));
    TEST_ASSERT_EQUAL_STRING(
        "connections need the full Bluetooth RAM profile (Bluetooth settings)",
        blm_cen_sentence(BLM_CEN_E_PROFILE));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth connection to that device is open already",
                             blm_cen_sentence(BLM_CEN_E_SAME));
    TEST_ASSERT_EQUAL_STRING(
        "2 Bluetooth connections are open already: the most add-ons can hold",
        blm_cen_sentence(BLM_CEN_E_FULL));
    TEST_ASSERT_EQUAL_STRING(
        "another Bluetooth connection is being made: try again in a few seconds",
        blm_cen_sentence(BLM_CEN_E_BUSY));
    TEST_ASSERT_EQUAL_STRING("Bluetooth has no room for another connection (memory profile)",
                             blm_cen_sentence(BLM_CEN_E_NO_ROOM));
    TEST_ASSERT_EQUAL_STRING("that Bluetooth connection is not open",
                             blm_cen_sentence(BLM_CEN_E_LINK));
    TEST_ASSERT_EQUAL_STRING("that Bluetooth connection is not up",
                             blm_cen_sentence(BLM_CEN_E_NOT_UP));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth request needs a service and a characteristic uuid",
                             blm_cen_sentence(BLM_CEN_E_UUID));
    TEST_ASSERT_EQUAL_STRING("4 Bluetooth requests are waiting on this connection already",
                             blm_cen_sentence(BLM_CEN_E_QUEUE));
    TEST_ASSERT_EQUAL_STRING("a Bluetooth write is 0..512 bytes with its data",
                             blm_cen_sentence(BLM_CEN_E_WLEN));
    TEST_ASSERT_EQUAL_STRING("too long to write without response",
                             blm_cen_sentence(BLM_CEN_E_NRLEN));
    TEST_ASSERT_EQUAL_STRING("", blm_cen_sentence(BLM_CEN_OK));
    TEST_ASSERT_EQUAL_STRING("", blm_cen_sentence(BLM_CEN_E_OTHER));
    blm_cen_other_sentence(-5, s, sizeof(s));
    TEST_ASSERT_EQUAL_STRING("the Bluetooth connection could not start (NimBLE error -5)", s);
}

static void test_central_error_codes(void)
{
    TEST_ASSERT_EQUAL(ESP_OK, blm_cen_esp_err(BLM_CEN_OK));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_OWNER));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_CB));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_PEER));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_ATYPE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_TIMEOUT));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_MTU));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_ARG, blm_cen_esp_err(BLM_CEN_E_UUID));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_cen_esp_err(BLM_CEN_E_OFF));
    TEST_ASSERT_EQUAL(ESP_ERR_NOT_SUPPORTED, blm_cen_esp_err(BLM_CEN_E_PROFILE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_cen_esp_err(BLM_CEN_E_SAME));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, blm_cen_esp_err(BLM_CEN_E_FULL));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_cen_esp_err(BLM_CEN_E_BUSY));
    TEST_ASSERT_EQUAL(ESP_FAIL, blm_cen_esp_err(BLM_CEN_E_NO_ROOM));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_cen_esp_err(BLM_CEN_E_LINK));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_STATE, blm_cen_esp_err(BLM_CEN_E_NOT_UP));
    TEST_ASSERT_EQUAL(ESP_ERR_NO_MEM, blm_cen_esp_err(BLM_CEN_E_QUEUE));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, blm_cen_esp_err(BLM_CEN_E_WLEN));
    TEST_ASSERT_EQUAL(ESP_ERR_INVALID_SIZE, blm_cen_esp_err(BLM_CEN_E_NRLEN));
    TEST_ASSERT_EQUAL(ESP_FAIL, blm_cen_esp_err(BLM_CEN_E_OTHER));
}

static void test_central_status_words(void)
{
    TEST_ASSERT_EQUAL_STRING("", blm_cen_status_text(0));
    TEST_ASSERT_EQUAL_STRING("timeout", blm_cen_status_text(BLE_MANAGER_CERR_TIMEOUT));
    TEST_ASSERT_EQUAL_STRING("not_found", blm_cen_status_text(BLE_MANAGER_CERR_NOT_FOUND));
    TEST_ASSERT_EQUAL_STRING("disconnected",
                             blm_cen_status_text(BLE_MANAGER_CERR_DISCONNECTED));
    TEST_ASSERT_EQUAL_STRING("pairing_refused", blm_cen_status_text(BLE_MANAGER_CERR_PAIRING));
    TEST_ASSERT_EQUAL_STRING("no_room", blm_cen_status_text(BLE_MANAGER_CERR_NO_ROOM));
    TEST_ASSERT_EQUAL_STRING("connect_failed", blm_cen_status_text(BLE_MANAGER_CERR_CONNECT));
    TEST_ASSERT_EQUAL_STRING("bluetooth_off", blm_cen_status_text(BLE_MANAGER_CERR_BT_OFF));
    TEST_ASSERT_EQUAL_STRING("too_many_services",
                             blm_cen_status_text(BLE_MANAGER_CERR_TOO_MANY));
    TEST_ASSERT_EQUAL_STRING("failed", blm_cen_status_text(BLE_MANAGER_CERR_FAILED));
    TEST_ASSERT_EQUAL_STRING("no_buffers", blm_cen_status_text(BLE_MANAGER_CERR_NO_BUFFERS));
    TEST_ASSERT_EQUAL_STRING("cancelled", blm_cen_status_text(BLE_MANAGER_CERR_CANCELLED));
    TEST_ASSERT_EQUAL_STRING("not_supported",
                             blm_cen_status_text(BLE_MANAGER_CERR_NOT_SUPPORTED));
    TEST_ASSERT_EQUAL_STRING("failed", blm_cen_status_text(9999));

    /* the device's ATT errors by name, the unnamed ones as "att_error" */
    TEST_ASSERT_EQUAL_STRING("read_not_permitted",
                             blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 2));
    TEST_ASSERT_EQUAL_STRING("insufficient_authentication",
                             blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 5));
    TEST_ASSERT_EQUAL_STRING("attribute_not_found",
                             blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0x0A));
    TEST_ASSERT_EQUAL_STRING("insufficient_encryption",
                             blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0x0F));
    TEST_ASSERT_EQUAL_STRING("insufficient_resources",
                             blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0x11));
    TEST_ASSERT_EQUAL_STRING("att_error", blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0x12));
    TEST_ASSERT_EQUAL_STRING("att_error", blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0xFE));
    TEST_ASSERT_EQUAL_STRING("failed", blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE));
    TEST_ASSERT_EQUAL_STRING("failed", blm_cen_status_text(BLE_MANAGER_CERR_ATT_BASE + 0x100));
}

static void test_central_host_error_mapping(void)
{
    TEST_ASSERT_EQUAL(0, blm_cen_status_of_hs(0));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_TIMEOUT, blm_cen_status_of_hs(BLM_HS_ETIMEOUT));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_DISCONNECTED, blm_cen_status_of_hs(BLM_HS_ENOTCONN));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NO_BUFFERS, blm_cen_status_of_hs(BLM_HS_ENOMEM));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_ATT_BASE + 5, blm_cen_status_of_hs(0x105));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_ATT_BASE + 0xFF, blm_cen_status_of_hs(0x1FF));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_FAILED, blm_cen_status_of_hs(0x100));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_FAILED, blm_cen_status_of_hs(0x200 + 8));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_FAILED, blm_cen_status_of_hs(-1));

    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_TIMEOUT, blm_cen_connect_status(BLM_HS_ETIMEOUT));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NO_ROOM, blm_cen_connect_status(0x200 + 0x07));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NO_ROOM, blm_cen_connect_status(0x200 + 0x09));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_CONNECT, blm_cen_connect_status(0x200 + 0x3E));
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_CONNECT, blm_cen_connect_status(2));

    TEST_ASSERT_EQUAL_HEX8(0x16, blm_cen_hci_reason(0x200 + 0x16, 0));
    TEST_ASSERT_EQUAL_HEX8(0x13, blm_cen_hci_reason(0x200 + 0x13, 0x16));
    TEST_ASSERT_EQUAL_HEX8(0x3E, blm_cen_hci_reason(0x200 + 0x3E, 0));
    TEST_ASSERT_EQUAL_HEX8(0x16, blm_cen_hci_reason(0, 0x16));      /* no HCI code: the default */
    TEST_ASSERT_EQUAL_HEX8(0x00, blm_cen_hci_reason(13, 0));
    TEST_ASSERT_EQUAL_HEX8(0x16, blm_cen_hci_reason(0x300, 0x16));
}

static void test_central_cccd_value(void)
{
    bool ok;

    TEST_ASSERT_EQUAL(1, blm_cen_cccd_value(BLM_CEN_PROP_NOTIFY, true, &ok));
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL(2, blm_cen_cccd_value(BLM_CEN_PROP_INDICATE, true, &ok));
    TEST_ASSERT_TRUE(ok);
    /* both: notify wins */
    TEST_ASSERT_EQUAL(1, blm_cen_cccd_value(BLM_CEN_PROP_NOTIFY | BLM_CEN_PROP_INDICATE, true,
                                            &ok));
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL(0, blm_cen_cccd_value(0x02 | 0x08, true, &ok));
    TEST_ASSERT_FALSE(ok);
    /* off is a zero whatever the properties are */
    TEST_ASSERT_EQUAL(0, blm_cen_cccd_value(0, false, &ok));
    TEST_ASSERT_TRUE(ok);
    TEST_ASSERT_EQUAL(0, blm_cen_cccd_value(BLM_CEN_PROP_NOTIFY, false, &ok));
    TEST_ASSERT_TRUE(ok);
}

static void test_central_uuids(void)
{
    static const uint8_t BASE_180F[16] =
    {
        0xFB, 0x34, 0x9B, 0x5F, 0x80, 0x00, 0x00, 0x80,
        0x00, 0x10, 0x00, 0x00, 0x0F, 0x18, 0x00, 0x00,
    };
    uint8_t u[16];
    uint16_t v = 0;
    const uint8_t raw16[2] = { 0x0F, 0x18 };
    const uint8_t raw32[4] = { 0x78, 0x56, 0x34, 0x12 };
    uint8_t raw128[16];

    TEST_ASSERT_TRUE(blm_cen_uuid_expand(raw16, 2, u));
    TEST_ASSERT_EQUAL_MEMORY(BASE_180F, u, 16);
    TEST_ASSERT_TRUE(blm_cen_uuid16(u, &v));
    TEST_ASSERT_EQUAL_HEX16(0x180F, v);

    TEST_ASSERT_TRUE(blm_cen_uuid_expand(raw32, 4, u));
    TEST_ASSERT_EQUAL_HEX8(0x78, u[12]);
    TEST_ASSERT_EQUAL_HEX8(0x12, u[15]);
    TEST_ASSERT_FALSE(blm_cen_uuid16(u, &v));       /* a 32 bit one is not a 16 bit one */

    for (int i = 0; i < 16; i++)
    {
        raw128[i] = (uint8_t)(i + 1);
    }

    TEST_ASSERT_TRUE(blm_cen_uuid_expand(raw128, 16, u));
    TEST_ASSERT_EQUAL_MEMORY(raw128, u, 16);
    TEST_ASSERT_FALSE(blm_cen_uuid16(u, &v));

    TEST_ASSERT_FALSE(blm_cen_uuid_expand(raw16, 3, u));
    TEST_ASSERT_FALSE(blm_cen_uuid_expand(raw16, 0, u));
    TEST_ASSERT_FALSE(blm_cen_uuid_expand(NULL, 2, u));
}

void run_central_tests(void)
{
    RUN_TEST(test_central_connect_ok_and_bounds);
    RUN_TEST(test_central_connect_arguments);
    RUN_TEST(test_central_connect_state_refusals);
    RUN_TEST(test_central_connect_order);
    RUN_TEST(test_central_request_checks);
    RUN_TEST(test_central_write_lengths);
    RUN_TEST(test_central_sentences);
    RUN_TEST(test_central_error_codes);
    RUN_TEST(test_central_status_words);
    RUN_TEST(test_central_host_error_mapping);
    RUN_TEST(test_central_cccd_value);
    RUN_TEST(test_central_uuids);
}
