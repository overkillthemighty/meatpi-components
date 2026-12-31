/*
 * This file is part of the MeatPi components project.
 *
 * Copyright (C) 2022-2026 MeatPi Electronics.
 * Written by Ali Slim <ali@meatpi.com>
 *
 * SPDX-License-Identifier: AGPL-3.0-or-later
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

/**
 * @file addon_ble_conn.c
 * @brief The Bluetooth connection of an add-on (2026-12-30, round 2; the
 *        permission `ble.connect`, the Berry calls addon_bind_ble_conn.c,
 *        the pure rules addon_ble_conn_core.c). One link per add-on, through
 *        ble_manager's central (owner "addon:<id>"), which pauses the scan for
 *        the connect and never pairs.
 *
 * ble_manager calls on_cev() on the NimBLE host task for every event of the
 * link: it copies the event into the add-on's queue (8 events, PSRAM, values cut
 * to 256 bytes; a NOTIFY of a characteristic that has one waiting replaces it,
 * unless the add-on subscribed it as a stream; a lost one sets gap on the next)
 * and wakes addon_run, never more and never a lock addon_run holds. addon_run
 * (addon_ble_conn_run.c, called from addon_ble_run) takes the events in order,
 * keeps the state of the link (connecting, up, ending), ends a lease when
 * lease_s have passed and calls the add-on's callbacks. The link's state is
 * addon_run's alone: the host task only puts events.
 *
 * A stop, crash, disable, restart, uninstall or sleep calls
 * addon_ble_conn_stopped() (through addon_ble_stopped()): the link ends and
 * ble_manager's barrier makes sure no callback runs after it returns.
 */
#include "addon_ble_conn_private.h"
#include "addon_ble_pick.h"

#include <stdio.h>
#include <string.h>

#include "esp_heap_caps.h"
#include "esp_timer.h"
#include "esp_log.h"

#include "ble_manager.h"

_Static_assert(ADDON_BLE_LINKS_MAX == BLE_MANAGER_CENTRAL_MAX,
               "the combination check says the links ble_manager has");

static const char *TAG = "addon_manager";

conn_t *cn_conn[ADDON_MAX];           /* allocated at the first connect, freed at stop */
uint8_t cn_phase[ADDON_MAX];          /* phase_t                       */
uint8_t cn_link[ADDON_MAX];           /* ble_manager's link number     */
uint8_t cn_end[ADDON_MAX];            /* addon_conn_end_t              */
uint16_t cn_mtu[ADDON_MAX];
int64_t cn_up_ms[ADDON_MAX];
static int64_t s_last_ms[ADDON_MAX];        /* start of the last attempt, -1: none */
static char s_last_id[ADDON_MAX][ADDON_ID_LEN];     /* whose attempt it was */
uint32_t cn_connects[ADDON_MAX];
uint32_t cn_fails[ADDON_MAX];
uint32_t cn_ndrop[ADDON_MAX];
static bool s_stale[ADDON_MAX];             /* the counts are of a start before this one */
static addon_chints_t s_hints[ADDON_MAX];
static bool s_inited;
static char s_why[BLE_MANAGER_CENTRAL_WHY + 32];    /* a refusal's sentence (addon_run) */

static void init_once(void)
{
    if (!s_inited)
    {
        for (size_t i = 0; i < ADDON_MAX; i++)
        {
            s_last_ms[i] = -1;
        }

        s_inited = true;
    }
}

void cn_owner_of(const addon_slot_t *s, char *out, size_t n)
{
    snprintf(out, n, "addon:%s", s->man.id);
}

/* ---- the host task's side: copy, wake -------------------------------------------------- */

_Static_assert(ADDON_DISC_MAX == BLE_MANAGER_DISC_MAX_ENTRIES,
               "the buffer holds what ble_manager's discovery can give");
_Static_assert(ADDON_DISC_SVC == BLE_MANAGER_DISC_SVC && ADDON_DISC_CHR == BLE_MANAGER_DISC_CHR,
               "the entry kinds are ble_manager's");

/* 2026-12-31: a DISCOVERED event's entries into the buffer of the connection (made by
   ble.services before it asked, so it is there; its pointer read under ble_mux), the
   count and the cut flag into the event. Outside the lock: between ble.services and
   this event the host task is the buffer's only writer and addon_run reads it only
   after taking the event. Field by field: no layout of ble_manager's is relied on. */
static void copy_discovered(addon_disc_buf_t *b, const ble_manager_cev_t *e,
                            addon_cev_t *ev)
{
    size_t n = e->len;

    ev->cut = e->more != 0;

    if (n > ADDON_DISC_MAX)
    {
        n = ADDON_DISC_MAX;
        ev->cut = true;
    }

    if (b == NULL || e->data == NULL || e->status != 0)
    {
        return;                         /* len 0: the status says why, or nothing is shown */
    }

    for (size_t i = 0; i < n; i++)
    {
        ble_manager_disc_entry_t d;

        memcpy(&d, e->data + i * sizeof(d), sizeof(d));
        b->e[i].kind = (d.kind == BLE_MANAGER_DISC_SVC) ? ADDON_DISC_SVC : ADDON_DISC_CHR;
        b->e[i].props = d.props;
        memcpy(b->e[i].uuid, d.uuid, 16);
        b->e[i].handle = d.handle;
    }

    ev->len = (uint16_t)n;
}

static void on_cev(const ble_manager_cev_t *e, void *ctx)
{
    conn_t *c = ctx;
    addon_cev_t ev;

    memset(&ev, 0, sizeof(ev));
    ev.op = e->op;
    ev.status = e->status;
    ev.mtu = e->mtu;
    ev.reason = e->reason;
    memcpy(ev.svc, e->svc, 16);
    memcpy(ev.chr, e->chr, 16);

    switch (e->kind)
    {
        case BLE_MANAGER_CEV_UP:         ev.kind = ADDON_CEV_UP; break;
        case BLE_MANAGER_CEV_FAILED:     ev.kind = ADDON_CEV_FAILED; break;
        case BLE_MANAGER_CEV_DOWN:       ev.kind = ADDON_CEV_DOWN; break;
        case BLE_MANAGER_CEV_READ:       ev.kind = ADDON_CEV_READ; break;
        case BLE_MANAGER_CEV_WRITTEN:    ev.kind = ADDON_CEV_WRITTEN; break;
        case BLE_MANAGER_CEV_NOTIFY:     ev.kind = ADDON_CEV_NOTIFY; break;
        case BLE_MANAGER_CEV_SUBSCRIBED: ev.kind = ADDON_CEV_SUBSCRIBED; break;
        case BLE_MANAGER_CEV_DISCOVERED: ev.kind = ADDON_CEV_DISCOVERED; break;
        default:                         return;    /* 2026-12-31: a kind we do not know is no
                                                       subscription: dropped, nobody woken */
    }

    if (e->kind == BLE_MANAGER_CEV_READ || e->kind == BLE_MANAGER_CEV_NOTIFY)
    {
        addon_cev_set_data(&ev, e->data, e->len);
    }

    if (e->kind == BLE_MANAGER_CEV_DISCOVERED)
    {
        portENTER_CRITICAL(&ble_mux);
        addon_disc_buf_t *b = c->disc;
        portEXIT_CRITICAL(&ble_mux);

        copy_discovered(b, e, &ev);     /* 2.5 KB at most: never with interrupts off */
    }

    portENTER_CRITICAL(&ble_mux);

    /* 2026-12-31: a stream subscription's notifications are never replaced; the table is
       read under ble_mux, and every write of it (subscribe, unsubscribe, a failed
       subscribe, the end of the link) is made under the same lock */
    ev.stream = e->kind == BLE_MANAGER_CEV_NOTIFY &&
                addon_csubs_stream(&c->subs, ev.svc, ev.chr);

    addon_cq_put_t r = addon_cq_put_subs(&c->q, &ev, &c->subs);

    portEXIT_CRITICAL(&ble_mux);

    if (r == ADDON_CQ_FULL)
    {
        __atomic_store_n(&c->overflow, true, __ATOMIC_RELEASE);
    }

    if (!__atomic_exchange_n(&ble_posted, true, __ATOMIC_ACQ_REL))
    {
        addon_wake();
    }
}

/* ---- starting and asking ------------------------------------------------------------------ */

static conn_t *ensure(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);

    if (cn_conn[i] != NULL)
    {
        return cn_conn[i];
    }

    if (!addon_mem_admit(&s->mem, sizeof(conn_t)))
    {
        return NULL;
    }

    conn_t *c = heap_caps_calloc(1, sizeof(conn_t), MALLOC_CAP_SPIRAM);

    if (c == NULL)
    {
        return NULL;
    }

    addon_cq_reset(&c->q);
    addon_mem_account(&s->mem, 0, sizeof(conn_t));
    cn_conn[i] = c;
    return c;
}

const char *addon_ble_conn_start(addon_slot_t *s, const addon_conn_req_t *r)
{
    uint8_t i = addon_slot_index(s);
    int64_t now = addon_now_ms();
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char cwhy[BLE_MANAGER_CENTRAL_WHY];
    ble_manager_peer_t p;
    uint8_t link = 0;

    init_once();

    /* every_s is a lease's (2026-12-30): it protects the device from a crash loop,
       so it counts across the add-on's restarts (s_last_ms is kept), but not
       from another add-on's attempt in the slot; a "long" connection has none */
    bool lease = addon_manifest_ble_conn(&s->man) == ADDON_BLE_CONN_LEASE;
    int64_t last = strcmp(s_last_id[i], s->man.id) == 0 ? s_last_ms[i] : -1;

    if (!addon_conn_gate(addon_perm_ble_connect_ok(&s->man.perms), cn_phase[i] != PH_IDLE,
                         addon_pick_active(), last, now,
                         lease ? addon_manifest_ble_every_s(&s->man) : 0, s_why,
                         sizeof(s_why)))
    {
        return s_why;
    }

    /* 2026-12-31: ble.connect:picked reaches only the devices picked in the
       add-on's own ble_device settings, as applied */
    if (addon_perm_ble_picked_only(&s->man.perms) &&
        !addon_pick_slot_allows(s, r->addr))
    {
        return ADDON_CONN_ERR_PICKED_ONLY;
    }

    conn_t *c = ensure(s);

    if (c == NULL)
    {
        return "no memory for the connection";
    }

    cn_owner_of(s, owner, sizeof(owner));
    memcpy(p.addr, r->addr, 6);
    p.addr_type = r->addr_type;

    int64_t t0 = esp_timer_get_time();
    esp_err_t e = ble_manager_central_connect(owner, &p, r->timeout_ms, ADDON_CONN_MTU_WISH,
                                              on_cev, c, &link, cwhy);

    addon_vm_io(esp_timer_get_time() - t0);

    if (e != ESP_OK)
    {
        snprintf(s_why, sizeof(s_why), "%s", cwhy);
        return s_why;
    }

    if (s_stale[i])
    {
        cn_connects[i] = 0;              /* the counts are of its last start */
        cn_fails[i] = 0;
        cn_ndrop[i] = 0;
        s_stale[i] = false;
    }

    s_last_ms[i] = now;                 /* every_s counts from an attempt that was not refused */
    snprintf(s_last_id[i], sizeof(s_last_id[i]), "%s", s->man.id);
    cn_link[i] = link;
    cn_end[i] = ADDON_CONN_END_NONE;
    cn_phase[i] = PH_CONNECTING;
    return NULL;
}

static const char *refused(char *w)
{
    snprintf(s_why, sizeof(s_why), "%s", w);
    return s_why;
}

/* a request needs a link that is up and no further wait than the table holds */
static const char *ready(addon_slot_t *s, conn_t **c, uint8_t *link, char *owner, size_t n)
{
    uint8_t i = addon_slot_index(s);

    if (cn_phase[i] != PH_UP || cn_conn[i] == NULL)
    {
        return ADDON_CONN_NOT_CONNECTED;
    }

    if (addon_cops_count(&cn_conn[i]->ops) >= ADDON_CONN_OPS)
    {
        return "too many Bluetooth requests are waiting";
    }

    *c = cn_conn[i];
    *link = cn_link[i];
    cn_owner_of(s, owner, n);
    return NULL;
}

const char *addon_ble_conn_read(addon_slot_t *s, const addon_uuid_t *svc,
                                const addon_uuid_t *chr, bool has_fn, uint32_t *op)
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];
    conn_t *c;
    uint8_t link;
    const char *no = ready(s, &c, &link, owner, sizeof(owner));

    if (no != NULL)
    {
        return no;
    }

    if (ble_manager_central_read(owner, link, svc->b, chr->b, op, w) != ESP_OK)
    {
        return refused(w);
    }

    (void)addon_cops_add(&c->ops, ADDON_COP_READ, *op, has_fn, svc->b, chr->b);
    return NULL;
}

const char *addon_ble_conn_write(addon_slot_t *s, const addon_uuid_t *svc,
                                 const addon_uuid_t *chr, const uint8_t *d, size_t n,
                                 bool response, bool has_fn, uint32_t *op)
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];
    conn_t *c;
    uint8_t link;
    const char *no = ready(s, &c, &link, owner, sizeof(owner));

    if (no != NULL)
    {
        return no;
    }

    if (ble_manager_central_write(owner, link, svc->b, chr->b, d, n, response, op, w) != ESP_OK)
    {
        return refused(w);
    }

    (void)addon_cops_add(&c->ops, ADDON_COP_WRITE, *op, has_fn, svc->b, chr->b);
    return NULL;
}

void cn_subs_drop(conn_t *c, const uint8_t svc[16], const uint8_t chr[16])
{
    portENTER_CRITICAL(&ble_mux);
    (void)addon_csubs_remove(&c->subs, svc, chr);
    addon_cq_gap_forget(&c->q, svc, chr);
    portEXIT_CRITICAL(&ble_mux);
}

void cn_subs_clear(conn_t *c)
{
    portENTER_CRITICAL(&ble_mux);
    addon_csubs_clear(&c->subs);
    addon_cq_gap_clear(&c->q);
    portEXIT_CRITICAL(&ble_mux);
}

const char *addon_ble_conn_subscribe(addon_slot_t *s, const addon_uuid_t *svc,
                                     const addon_uuid_t *chr, bool on, bool stream,
                                     uint32_t *op)
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];
    conn_t *c;
    uint8_t link;
    bool existed = false;
    bool was_stream = false;
    bool ok = true;
    const char *no = ready(s, &c, &link, owner, sizeof(owner));

    if (no != NULL)
    {
        return no;
    }

    if (on)
    {
        portENTER_CRITICAL(&ble_mux);
        was_stream = addon_csubs_stream(&c->subs, svc->b, chr->b);
        ok = addon_csubs_add(&c->subs, svc->b, chr->b, stream, &existed);
        portEXIT_CRITICAL(&ble_mux);
    }

    if (on && !ok)
    {
        snprintf(s_why, sizeof(s_why), "%d characteristics are subscribed already: the most",
                 ADDON_CONN_SUBS);
        return s_why;
    }

    if (!on && !addon_csubs_has(&c->subs, svc->b, chr->b))
    {
        return "not subscribed to that characteristic";
    }

    if (ble_manager_central_subscribe(owner, link, svc->b, chr->b, on, op, w) != ESP_OK)
    {
        if (on && !existed)
        {
            cn_subs_drop(c, svc->b, chr->b);
        }
        else if (on)
        {
            /* 2026-12-31: a refused re-subscribe leaves the mode as it was */
            portENTER_CRITICAL(&ble_mux);
            addon_csubs_set_stream(&c->subs, svc->b, chr->b, was_stream);
            portEXIT_CRITICAL(&ble_mux);
        }

        return refused(w);
    }

    if (!on)
    {
        cn_subs_drop(c, svc->b, chr->b);
    }

    (void)addon_cops_add(&c->ops, on ? ADDON_COP_SUB : ADDON_COP_UNSUB, *op, false,
                         svc->b, chr->b);
    return NULL;
}

/* 2026-12-31: the buffer of a discovery, made the first time it is asked for (PSRAM,
   counted against the add-on); the host task sees it under ble_mux */
static bool disc_buf(addon_slot_t *s, conn_t *c)
{
    if (c->disc != NULL)
    {
        return true;
    }

    if (!addon_mem_admit(&s->mem, sizeof(addon_disc_buf_t)))
    {
        return false;
    }

    addon_disc_buf_t *b = heap_caps_calloc(1, sizeof(*b), MALLOC_CAP_SPIRAM);

    if (b == NULL)
    {
        return false;
    }

    addon_mem_account(&s->mem, 0, sizeof(*b));
    portENTER_CRITICAL(&ble_mux);
    c->disc = b;
    portEXIT_CRITICAL(&ble_mux);
    return true;
}

const char *addon_ble_conn_discover(addon_slot_t *s, uint32_t *op)
{
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];
    conn_t *c;
    uint8_t link;
    const char *no = ready(s, &c, &link, owner, sizeof(owner));

    if (no != NULL)
    {
        return no;
    }

    if (addon_cops_has_kind(&c->ops, ADDON_COP_DISC))
    {
        return ADDON_CONN_DISC_BUSY;
    }

    if (!disc_buf(s, c))
    {
        return "no memory for the discovery";
    }

    if (ble_manager_central_discover(owner, link, op, w) != ESP_OK)
    {
        return refused(w);
    }

    static const uint8_t NONE[16];

    (void)addon_cops_add(&c->ops, ADDON_COP_DISC, *op, true, NONE, NONE);
    return NULL;
}

bool addon_ble_conn_disconnect(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);
    char owner[BLE_MANAGER_SCAN_OWNER_LEN];
    char w[BLE_MANAGER_CENTRAL_WHY];

    if (cn_phase[i] != PH_UP && cn_phase[i] != PH_CONNECTING)
    {
        return false;
    }

    cn_owner_of(s, owner, sizeof(owner));

    if (ble_manager_central_disconnect(owner, cn_link[i], w) != ESP_OK)
    {
        return false;                   /* gone already: its DOWN is waiting */
    }

    cn_end[i] = ADDON_CONN_END_CLOSED;
    cn_phase[i] = PH_ENDING;
    return true;
}

bool addon_ble_conn_up(uint8_t slot)
{
    return cn_phase[slot] == PH_UP;
}

unsigned addon_ble_conn_links(uint8_t slot)
{
    return (cn_phase[slot] == PH_UP || cn_phase[slot] == PH_ENDING) ? 1u : 0u;
}

void addon_ble_conn_info(uint8_t slot, bool *connected, uint32_t *connects,
                         uint32_t *fails, uint32_t *notifies_dropped)
{
    *connected = __atomic_load_n(&cn_phase[slot], __ATOMIC_RELAXED) == PH_UP;
    *connects = __atomic_load_n(&cn_connects[slot], __ATOMIC_RELAXED);
    *fails = __atomic_load_n(&cn_fails[slot], __ATOMIC_RELAXED);
    *notifies_dropped = __atomic_load_n(&cn_ndrop[slot], __ATOMIC_RELAXED);
}

uint8_t addon_ble_conn_type_hint(uint8_t slot, const uint8_t addr[6])
{
    uint8_t t = 0;

    return addon_chints_get(&s_hints[slot], addr, &t) ? t : 0;
}

void addon_ble_conn_note_report(uint8_t slot, const uint8_t addr[6], uint8_t type)
{
    addon_chints_put(&s_hints[slot], addr, type);
}

/* ---- the end ---------------------------------------------------------------------------- */

void addon_ble_conn_stopped(addon_slot_t *s)
{
    uint8_t i = addon_slot_index(s);
    conn_t *c = cn_conn[i];

    addon_chints_clear(&s_hints[i]);

    if (c == NULL && cn_phase[i] == PH_IDLE)
    {
        return;
    }

    char owner[BLE_MANAGER_SCAN_OWNER_LEN];

    cn_owner_of(s, owner, sizeof(owner));
    ble_manager_central_end_owner(owner);       /* the barrier: no callback after it */

    cn_conn[i] = NULL;
    cn_phase[i] = PH_IDLE;
    cn_link[i] = 0;
    cn_end[i] = ADDON_CONN_END_NONE;
    s_stale[i] = true;

    if (c != NULL)
    {
        cn_ndrop[i] = c->q.dropped;

        if (c->disc != NULL)            /* 2026-12-31: after the barrier, nothing writes it */
        {
            heap_caps_free(c->disc);
            addon_mem_account(&s->mem, sizeof(addon_disc_buf_t), 0);
        }

        heap_caps_free(c);
        addon_mem_account(&s->mem, sizeof(conn_t), 0);
    }

    ESP_LOGI(TAG, "%s: its Bluetooth connection is ended", s->man.id);
}

