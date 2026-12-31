/**
 * @file test_central_data.c
 * @brief Host tests for the central's pure layer (2026-12-30), the data: the
 *        request queue (order, wrap-around, data), the discovery cache
 *        (limits, lookups by uuid and by handle), the plan of what a request
 *        needs next, and the decisions of pausing the scan arbiter's scan
 *        for a connect. The judgement is test_central.c.
 */
#include <stdio.h>
#include <string.h>

#include "unity.h"

#include "ble_manager_central_private.h"
#include "ble_manager_private.h"

static blm_cen_op_t mk(blm_op_kind_t kind, uint32_t op, uint16_t len)
{
    blm_cen_op_t h = { .kind = kind, .op = op, .len = len };

    return h;
}

static void test_central_queue(void)
{
    static blm_cen_q_t q;
    uint8_t d[BLM_CEN_VAL_MAX];
    uint32_t ctr = 0;

    memset(&q, 0, sizeof(q));
    blm_cq_clear(&q);
    TEST_ASSERT_NULL(blm_cq_head(&q));
    TEST_ASSERT_EQUAL(0, blm_cq_count(&q));
    blm_cq_pop(&q);                                 /* popping nothing is harmless */
    TEST_ASSERT_EQUAL(0, blm_cq_count(&q));

    memset(d, 0x11, sizeof(d));

    for (uint32_t i = 1; i <= BLM_CEN_Q_MAX; i++)
    {
        blm_cen_op_t h = mk(BLM_OP_WRITE, i, 3);

        d[0] = (uint8_t)i;
        TEST_ASSERT_TRUE(blm_cq_push(&q, &h, d));
    }

    /* the fifth is refused whole */
    blm_cen_op_t extra = mk(BLM_OP_READ, 99, 0);

    TEST_ASSERT_FALSE(blm_cq_push(&q, &extra, NULL));
    TEST_ASSERT_EQUAL(BLM_CEN_Q_MAX, blm_cq_count(&q));

    /* in order, with their own data */
    for (uint32_t i = 1; i <= BLM_CEN_Q_MAX; i++)
    {
        TEST_ASSERT_EQUAL(i, blm_cq_head(&q)->op);
        TEST_ASSERT_EQUAL_HEX8((uint8_t)i, blm_cq_head_data(&q)[0]);
        TEST_ASSERT_EQUAL_HEX8(0x11, blm_cq_head_data(&q)[2]);
        blm_cq_pop(&q);
    }

    TEST_ASSERT_NULL(blm_cq_head(&q));

    /* wrap-around: two in, one out, three in again */
    blm_cen_op_t a = mk(BLM_OP_READ, 10, 0);
    blm_cen_op_t b = mk(BLM_OP_WRITE, 11, 512);

    memset(d, 0x5A, sizeof(d));
    TEST_ASSERT_TRUE(blm_cq_push(&q, &a, NULL));
    TEST_ASSERT_TRUE(blm_cq_push(&q, &b, d));
    blm_cq_pop(&q);

    for (uint32_t i = 12; i <= 14; i++)
    {
        blm_cen_op_t h = mk(BLM_OP_SUBSCRIBE, i, 0);

        TEST_ASSERT_TRUE(blm_cq_push(&q, &h, NULL));
    }

    TEST_ASSERT_FALSE(blm_cq_push(&q, &a, NULL));
    TEST_ASSERT_EQUAL(11, blm_cq_head(&q)->op);
    TEST_ASSERT_EQUAL(512, blm_cq_head(&q)->len);
    TEST_ASSERT_EQUAL_HEX8(0x5A, blm_cq_head_data(&q)[511]);    /* the whole 512 bytes */
    blm_cq_pop(&q);
    TEST_ASSERT_EQUAL(12, blm_cq_head(&q)->op);

    /* longer than a value can be: refused */
    blm_cq_clear(&q);

    blm_cen_op_t big = mk(BLM_OP_WRITE, 1, BLM_CEN_VAL_MAX + 1);

    TEST_ASSERT_FALSE(blm_cq_push(&q, &big, d));
    TEST_ASSERT_EQUAL(0, blm_cq_count(&q));

    /* op ids: from 1, never 0, also across the wrap */
    TEST_ASSERT_EQUAL(1, blm_cen_next_op(&ctr));
    TEST_ASSERT_EQUAL(2, blm_cen_next_op(&ctr));
    ctr = 0xFFFFFFFFu;
    TEST_ASSERT_EQUAL(1, blm_cen_next_op(&ctr));
}

static uint8_t u16air(uint8_t *out, uint16_t v)
{
    const uint8_t raw[2] = { (uint8_t)v, (uint8_t)(v >> 8) };

    (void)blm_cen_uuid_expand(raw, 2, out);
    return out[12];
}

static void test_central_cache_limits(void)
{
    static blm_dc_t dc;
    uint8_t u[16];

    memset(&dc, 0, sizeof(dc));
    blm_dc_clear(&dc);

    for (uint16_t i = 0; i < BLM_CEN_SVC_MAX; i++)
    {
        (void)u16air(u, (uint16_t)(0x1800 + i));
        TEST_ASSERT_EQUAL(i, blm_dc_add_svc(&dc, u, (uint16_t)(i * 10 + 1),
                                            (uint16_t)(i * 10 + 9)));
    }

    (void)u16air(u, 0x1900);
    TEST_ASSERT_EQUAL(-1, blm_dc_add_svc(&dc, u, 100, 110));       /* the fifth */
    TEST_ASSERT_EQUAL(BLM_CEN_SVC_MAX, dc.nsvc);

    (void)u16air(u, 0x1802);
    TEST_ASSERT_EQUAL(2, blm_dc_find_svc(&dc, u));
    (void)u16air(u, 0x1900);
    TEST_ASSERT_EQUAL(-1, blm_dc_find_svc(&dc, u));

    /* 16 characteristics fit a service, the 17th is dropped */
    blm_dc_svc_t *s = &dc.svc[0];

    for (uint16_t i = 0; i < BLM_CEN_CHR_MAX; i++)
    {
        (void)u16air(u, (uint16_t)(0x2A00 + i));
        TEST_ASSERT_TRUE(blm_dc_add_chr(s, u, (uint16_t)(2 + i * 2),
                                        (uint16_t)(3 + i * 2), 0x12));
    }

    (void)u16air(u, 0x2AFF);
    TEST_ASSERT_FALSE(blm_dc_add_chr(s, u, 90, 91, 0x02));
    TEST_ASSERT_EQUAL(BLM_CEN_CHR_MAX, s->nchr);
    (void)u16air(u, 0x2A05);
    TEST_ASSERT_EQUAL(5, blm_dc_find_chr(s, u));
    (void)u16air(u, 0x2AFF);
    TEST_ASSERT_EQUAL(-1, blm_dc_find_chr(s, u));

    /* a notification finds its characteristic by value handle */
    int si = -1;
    int ci = -1;

    TEST_ASSERT_TRUE(blm_dc_find_handle(&dc, 3 + 7 * 2, &si, &ci));
    TEST_ASSERT_EQUAL(0, si);
    TEST_ASSERT_EQUAL(7, ci);
    TEST_ASSERT_FALSE(blm_dc_find_handle(&dc, 2, &si, &ci));       /* a definition handle */
    TEST_ASSERT_FALSE(blm_dc_find_handle(&dc, 500, &si, &ci));
    blm_dc_clear(&dc);
    TEST_ASSERT_FALSE(blm_dc_find_handle(&dc, 3, &si, &ci));
}

static void fill_op(blm_cen_op_t *op, blm_op_kind_t kind, uint16_t svc, uint16_t chr)
{
    memset(op, 0, sizeof(*op));
    op->kind = kind;
    op->on = true;
    (void)u16air(op->svc, svc);
    (void)u16air(op->chr, chr);
}

static void test_central_plan(void)
{
    static blm_dc_t dc;
    blm_cen_op_t op;
    blm_plan_t pl;
    uint8_t u[16];

    memset(&dc, 0, sizeof(dc));
    fill_op(&op, BLM_OP_READ, 0x180F, 0x2A19);

    /* nothing cached: find the service */
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_DISC_SVC, pl.kind);

    /* the service is known: its characteristics */
    (void)u16air(u, 0x180F);
    TEST_ASSERT_EQUAL(0, blm_dc_add_svc(&dc, u, 10, 20));
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_DISC_CHR, pl.kind);
    TEST_ASSERT_EQUAL(10, pl.start);
    TEST_ASSERT_EQUAL(20, pl.end);
    TEST_ASSERT_EQUAL(0, pl.svc);

    /* asked and the characteristic is not there */
    dc.svc[0].chrs_done = true;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_FAIL, pl.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NOT_FOUND, pl.status);

    /* there: a read goes to its value handle, a write too */
    (void)u16air(u, 0x2A19);
    TEST_ASSERT_TRUE(blm_dc_add_chr(&dc.svc[0], u, 11, 12, 0x12));
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_IO, pl.kind);
    TEST_ASSERT_EQUAL(12, pl.handle);
    op.kind = BLM_OP_WRITE;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_IO, pl.kind);
    TEST_ASSERT_EQUAL(12, pl.handle);

    /* a subscribe needs the CCCD: between this value and the end of the service */
    op.kind = BLM_OP_SUBSCRIBE;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_DISC_DSC, pl.kind);
    TEST_ASSERT_EQUAL(12, pl.start);   /* the value handle: the host asks from +1 */
    TEST_ASSERT_EQUAL(20, pl.end);
    TEST_ASSERT_EQUAL(0, pl.chr);

    /* ... or before the next characteristic's definition */
    (void)u16air(u, 0x2A1A);
    TEST_ASSERT_TRUE(blm_dc_add_chr(&dc.svc[0], u, 16, 17, 0x02));
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_DISC_DSC, pl.kind);
    TEST_ASSERT_EQUAL(12, pl.start);
    TEST_ASSERT_EQUAL(15, pl.end);

    /* found: the write goes to the CCCD with the notify value; off writes 0 */
    dc.svc[0].chr[0].cccd = 13;
    dc.svc[0].chr[0].dsc_done = true;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_IO, pl.kind);
    TEST_ASSERT_EQUAL(13, pl.handle);
    TEST_ASSERT_EQUAL(1, pl.cccd_value);
    op.on = false;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_IO, pl.kind);
    TEST_ASSERT_EQUAL(0, pl.cccd_value);

    /* descriptors asked and no CCCD: not_found; a characteristic that cannot
       notify or indicate: not_supported (before any descriptor is asked) */
    dc.svc[0].chr[0].cccd = 0;
    op.on = true;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_FAIL, pl.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NOT_FOUND, pl.status);

    fill_op(&op, BLM_OP_SUBSCRIBE, 0x180F, 0x2A1A);
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_FAIL, pl.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NOT_SUPPORTED, pl.status);

    /* a characteristic whose value handle is the last of the service has no room
       for a descriptor */
    dc.svc[0].chr[1].props = 0x10;
    dc.svc[0].end = 17;
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_FAIL, pl.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_NOT_FOUND, pl.status);
}

static void test_central_plan_service_limit(void)
{
    static blm_dc_t dc;
    blm_cen_op_t op;
    blm_plan_t pl;
    uint8_t u[16];

    memset(&dc, 0, sizeof(dc));

    for (uint16_t i = 0; i < BLM_CEN_SVC_MAX; i++)
    {
        (void)u16air(u, (uint16_t)(0x1800 + i));
        (void)blm_dc_add_svc(&dc, u, (uint16_t)(i * 10 + 1), (uint16_t)(i * 10 + 9));
    }

    /* a service of the cache is planned as before ... */
    fill_op(&op, BLM_OP_READ, 0x1801, 0x2A00);
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_DISC_CHR, pl.kind);

    /* ... a fifth one has no place */
    fill_op(&op, BLM_OP_READ, 0x1900, 0x2A00);
    blm_cen_plan(&dc, &op, &pl);
    TEST_ASSERT_EQUAL(BLM_PLAN_FAIL, pl.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_TOO_MANY, pl.status);
}

static void test_central_scan_pause(void)
{
    /* a scan runs: cancel the controller's, once */
    TEST_ASSERT_EQUAL(BLM_PAUSE_CANCEL, blm_scan_pause_act(true, false));
    TEST_ASSERT_EQUAL(BLM_PAUSE_NOTHING, blm_scan_pause_act(true, true));
    /* none runs: only the block on new starts */
    TEST_ASSERT_EQUAL(BLM_PAUSE_NOTHING, blm_scan_pause_act(false, false));
    TEST_ASSERT_EQUAL(BLM_PAUSE_NOTHING, blm_scan_pause_act(false, true));

    /* the connect is over: a scan its owner still holds starts again, nothing
       else does (a scan that was stopped meanwhile stays stopped) */
    TEST_ASSERT_EQUAL(BLM_RESUME_RESTART, blm_scan_resume_act(true, true));
    TEST_ASSERT_EQUAL(BLM_RESUME_NOTHING, blm_scan_resume_act(true, false));
    TEST_ASSERT_EQUAL(BLM_RESUME_NOTHING, blm_scan_resume_act(false, true));
    TEST_ASSERT_EQUAL(BLM_RESUME_NOTHING, blm_scan_resume_act(false, false));

    /* no restart and no start reaches the controller while paused */
    TEST_ASSERT_TRUE(blm_scan_may_run(false));
    TEST_ASSERT_FALSE(blm_scan_may_run(true));

    /* 2026-12-30: a start during the pause is held, not refused "busy" */
    TEST_ASSERT_EQUAL(BLM_START_NOW, blm_scan_start_act(false));
    TEST_ASSERT_EQUAL(BLM_START_DEFERRED, blm_scan_start_act(true));
}

static void test_central_mtu_timeout(void)
{
    /* 2026-12-30: 3 s after the connect event, still waiting: the link ends,
       FAILED "timeout" (never UP with an exchange outstanding) */
    TEST_ASSERT_EQUAL_UINT(3000, BLM_CEN_MTU_TIMEOUT_MS);
    TEST_ASSERT_EQUAL(BLM_MTU_FAIL, blm_cen_mtu_timeout_act(true, false));
    /* the exchange ended first (the link is UP): the timer does nothing */
    TEST_ASSERT_EQUAL(BLM_MTU_NOTHING, blm_cen_mtu_timeout_act(false, false));
    /* an end was asked: the link goes, no UP */
    TEST_ASSERT_EQUAL(BLM_MTU_NOTHING, blm_cen_mtu_timeout_act(true, true));
    TEST_ASSERT_EQUAL(BLM_MTU_NOTHING, blm_cen_mtu_timeout_act(false, true));

    /* a late result of the exchange is ignored once the timeout ended the link */
    TEST_ASSERT_TRUE(blm_cen_mtu_result_ok(false));
    TEST_ASSERT_FALSE(blm_cen_mtu_result_ok(true));

    /* 2026-12-30: a lost link is no UP; a refused exchange still is */
    TEST_ASSERT_TRUE(blm_cen_mtu_err_is_link_loss(7));      /* BLE_HS_ENOTCONN */
    TEST_ASSERT_TRUE(blm_cen_mtu_err_is_link_loss(13));     /* BLE_HS_ETIMEOUT */
    TEST_ASSERT_FALSE(blm_cen_mtu_err_is_link_loss(0));
    TEST_ASSERT_FALSE(blm_cen_mtu_err_is_link_loss(0x100 + 0x06));  /* ATT: not supported */
    TEST_ASSERT_FALSE(blm_cen_mtu_err_is_link_loss(3));
}

static void test_central_owner_and_ends(void)
{
    /* a request counts only on a link of its own owner (2026-12-30) */
    TEST_ASSERT_TRUE(blm_cen_owner_matches("addon:a", "addon:a"));
    TEST_ASSERT_FALSE(blm_cen_owner_matches("addon:a", "addon:b"));
    TEST_ASSERT_FALSE(blm_cen_owner_matches("addon:a", "addon:"));
    TEST_ASSERT_FALSE(blm_cen_owner_matches("addon:a", "addon:aa"));
    TEST_ASSERT_FALSE(blm_cen_owner_matches("", ""));       /* a free slot has no owner */
    TEST_ASSERT_FALSE(blm_cen_owner_matches(NULL, "addon:a"));
    TEST_ASSERT_FALSE(blm_cen_owner_matches("addon:a", NULL));

    /* a request that found the link broken or timed out: no next request */
    TEST_ASSERT_TRUE(blm_cen_status_ends_link(BLE_MANAGER_CERR_DISCONNECTED));
    TEST_ASSERT_TRUE(blm_cen_status_ends_link(BLE_MANAGER_CERR_TIMEOUT));
    TEST_ASSERT_FALSE(blm_cen_status_ends_link(0));
    TEST_ASSERT_FALSE(blm_cen_status_ends_link(BLE_MANAGER_CERR_NOT_FOUND));
    TEST_ASSERT_FALSE(blm_cen_status_ends_link(BLE_MANAGER_CERR_ATT_BASE + 5));
}

static void test_central_store_guard(void)
{
    /* nothing of a central link lands in the bond store, and a full store
       never evicts a phone's bond for it */
    TEST_ASSERT_EQUAL(BLM_STORE_REFUSE, blm_cen_store_write_act(true, true, false));
    TEST_ASSERT_EQUAL(BLM_STORE_PASS, blm_cen_store_write_act(true, false, false));
    TEST_ASSERT_EQUAL(BLM_STORE_PASS, blm_cen_store_write_act(false, true, false));
    TEST_ASSERT_EQUAL(BLM_STORE_PASS, blm_cen_store_write_act(false, false, false));
    /* a bond that exists already (a phone that is also a central link's
       identity) is left alone */
    TEST_ASSERT_EQUAL(BLM_STORE_PASS, blm_cen_store_write_act(true, true, true));
    TEST_ASSERT_EQUAL(BLM_STORE_REFUSE, blm_cen_store_full_act(true));
    TEST_ASSERT_EQUAL(BLM_STORE_PASS, blm_cen_store_full_act(false));
}

static void test_central_sync(void)
{
    /* the callbacks in flight, by owner */
    blm_cbt_t t;

    blm_cbt_init(&t);
    TEST_ASSERT_EQUAL_UINT(0, blm_cbt_busy(&t, "addon:a"));
    TEST_ASSERT_TRUE(blm_cbt_enter(&t, "addon:a"));
    TEST_ASSERT_TRUE(blm_cbt_enter(&t, "addon:a"));
    TEST_ASSERT_TRUE(blm_cbt_enter(&t, "addon:b"));
    TEST_ASSERT_EQUAL_UINT(2, blm_cbt_busy(&t, "addon:a"));
    TEST_ASSERT_EQUAL_UINT(1, blm_cbt_busy(&t, "addon:b"));
    TEST_ASSERT_EQUAL_UINT(3, blm_cbt_busy(&t, NULL));
    TEST_ASSERT_EQUAL_UINT(0, blm_cbt_busy(&t, "addon:c"));
    blm_cbt_leave(&t, "addon:a");
    TEST_ASSERT_EQUAL_UINT(1, blm_cbt_busy(&t, "addon:a"));
    blm_cbt_leave(&t, "addon:a");
    blm_cbt_leave(&t, "addon:a");       /* a leave with none in flight changes nothing */
    TEST_ASSERT_EQUAL_UINT(0, blm_cbt_busy(&t, "addon:a"));
    TEST_ASSERT_EQUAL_UINT(1, blm_cbt_busy(&t, "addon:b"));

    /* an owner's entry is reused once it is 0, and the table is full only at 8 owners */
    for (int i = 0; i < BLM_CBT_MAX - 1; i++)
    {
        char name[16];

        snprintf(name, sizeof(name), "addon:x%d", i);
        TEST_ASSERT_TRUE(blm_cbt_enter(&t, name));
    }

    TEST_ASSERT_FALSE(blm_cbt_enter(&t, "addon:late"));
    blm_cbt_leave(&t, "addon:b");
    TEST_ASSERT_TRUE(blm_cbt_enter(&t, "addon:late"));

    /* the host-task call: a call that did not start is taken back and never runs */
    blm_rpc_t r = { 0 };

    blm_rpc_arm(&r);
    TEST_ASSERT_EQUAL(BLM_RPC_QUEUED, blm_rpc_state(&r));
    TEST_ASSERT_TRUE(blm_rpc_take_back(&r));
    TEST_ASSERT_EQUAL(BLM_RPC_TAKEN, blm_rpc_state(&r));
    TEST_ASSERT_FALSE(blm_rpc_start(&r));           /* the host task finds it taken */

    /* one that started cannot be taken back: it is waited for */
    blm_rpc_arm(&r);
    TEST_ASSERT_TRUE(blm_rpc_start(&r));
    TEST_ASSERT_EQUAL(BLM_RPC_RUNNING, blm_rpc_state(&r));
    TEST_ASSERT_FALSE(blm_rpc_take_back(&r));
    TEST_ASSERT_FALSE(blm_rpc_start(&r));           /* and does not start twice */
    blm_rpc_finish(&r);
    TEST_ASSERT_EQUAL(BLM_RPC_DONE, blm_rpc_state(&r));
    TEST_ASSERT_FALSE(blm_rpc_take_back(&r));
}

/* the forced end (2026-12-30): a link that was UP ends with DOWN, one that never
   was (CONNECTING, MTU) with FAILED; the link's own cause wins over the call's */
static void test_central_force_event(void)
{
    blm_force_ev_t e = blm_cen_force_event(BLM_CL_UP, 0, BLE_MANAGER_CERR_DISCONNECTED);

    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_DOWN, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_DISCONNECTED, e.status);

    e = blm_cen_force_event(BLM_CL_UP, BLE_MANAGER_CERR_BT_OFF, BLE_MANAGER_CERR_DISCONNECTED);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_DOWN, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_BT_OFF, e.status);

    /* an MTU state link: FAILED, with the timeout the timer set */
    e = blm_cen_force_event(BLM_CL_MTU, BLE_MANAGER_CERR_TIMEOUT, 0);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_FAILED, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_TIMEOUT, e.status);

    e = blm_cen_force_event(BLM_CL_MTU, 0, BLE_MANAGER_CERR_BT_OFF);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_FAILED, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_BT_OFF, e.status);

    e = blm_cen_force_event(BLM_CL_CONNECTING, 0, BLE_MANAGER_CERR_CANCELLED);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_FAILED, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_CANCELLED, e.status);

    /* a FAILED never carries 0 (that reads as success) */
    e = blm_cen_force_event(BLM_CL_MTU, 0, 0);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CEV_FAILED, e.kind);
    TEST_ASSERT_EQUAL(BLE_MANAGER_CERR_DISCONNECTED, e.status);
}

/* a forced end that names a link by its token leaves a reused slot alone */
static void test_central_force_generation(void)
{
    TEST_ASSERT_TRUE(blm_cen_force_gen_ok(false, 0, 7));    /* by owner or all: any */
    TEST_ASSERT_TRUE(blm_cen_force_gen_ok(true, 7, 7));
    TEST_ASSERT_FALSE(blm_cen_force_gen_ok(true, 7, 8));    /* the slot was reused */
    TEST_ASSERT_FALSE(blm_cen_force_gen_ok(true, 255, 0));  /* and the counter wraps */
    TEST_ASSERT_TRUE(blm_cen_force_gen_ok(true, 0, 0));
}

/* the host task's answer: in line only when it does not run; busy is waited for,
   bounded, and then no link is touched */
static void test_central_force_act(void)
{
    TEST_ASSERT_EQUAL(BLM_FORCE_DONE, blm_cen_force_act(BLM_RUN_DONE, 1));
    TEST_ASSERT_EQUAL(BLM_FORCE_DONE, blm_cen_force_act(BLM_RUN_WEDGED, 1));
    TEST_ASSERT_EQUAL(BLM_FORCE_INLINE, blm_cen_force_act(BLM_RUN_NEVER, 1));
    TEST_ASSERT_EQUAL(BLM_FORCE_INLINE, blm_cen_force_act(BLM_RUN_NEVER, BLM_FORCE_TRIES));

    for (unsigned t = 1; t < BLM_FORCE_TRIES; t++)
    {
        TEST_ASSERT_EQUAL(BLM_FORCE_RETRY, blm_cen_force_act(BLM_RUN_BUSY, t));
    }

    TEST_ASSERT_EQUAL(BLM_FORCE_GIVE_UP, blm_cen_force_act(BLM_RUN_BUSY, BLM_FORCE_TRIES));
    TEST_ASSERT_EQUAL(BLM_FORCE_GIVE_UP, blm_cen_force_act(BLM_RUN_BUSY, BLM_FORCE_TRIES + 1));
}

void run_central_data_tests(void)
{
    RUN_TEST(test_central_queue);
    RUN_TEST(test_central_cache_limits);
    RUN_TEST(test_central_plan);
    RUN_TEST(test_central_plan_service_limit);
    RUN_TEST(test_central_scan_pause);
    RUN_TEST(test_central_mtu_timeout);
    RUN_TEST(test_central_owner_and_ends);
    RUN_TEST(test_central_store_guard);
    RUN_TEST(test_central_sync);
    RUN_TEST(test_central_force_event);
    RUN_TEST(test_central_force_generation);
    RUN_TEST(test_central_force_act);
}
