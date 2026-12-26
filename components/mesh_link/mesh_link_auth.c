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
 * @file mesh_link_auth.c
 * @brief The command gate (pure, host-tested).
 */
#include "mesh_link_auth.h"

#include <ctype.h>
#include <stdio.h>
#include <string.h>

#define ML_EPOCH_MIN_DIGITS 9    /* an epoch, not a small argument */

void ml_auth_state_init(ml_auth_state_t *st)
{
    memset(st, 0, sizeof(*st));
}

const char *ml_verdict_word(ml_verdict_t v)
{
    switch (v)
    {
        case ML_V_ACCEPT:      return "ok";
        case ML_V_IGNORE:      return "ignored";
        case ML_V_STRANGER:    return "stranger";
        case ML_V_NOT_PKI:     return "not_pki";
        case ML_V_KEY:         return "wrong_key";
        case ML_V_FORMAT:      return "format";
        case ML_V_UNKNOWN_CMD: return "unknown_cmd";
        case ML_V_NO_CLOCK:    return "no_clock";
        case ML_V_STALE:       return "stale";
        case ML_V_FUTURE:      return "future";
        case ML_V_BEFORE_BOOT: return "before_boot";
        case ML_V_REPLAY:      return "replay";
        case ML_V_CHALLENGE:   return "challenge";
        case ML_V_CHAL_LIMIT:  return "rate_limited";
        case ML_V_BAD_CODE:    return "bad_code";
        case ML_V_LOCKED:      return "locked";
        case ML_V_LOCK_NOTICE: return "locked";
        default:               return "?";
    }
}

/* what a person on a phone reads in a refusal: the reason in plain words and what
 * to send next (the machine word stays in mesh.refused and in `recent`) */
static const char *reason_plain(ml_verdict_t v)
{
    switch (v)
    {
        case ML_V_FORMAT:      return "could not read the command";
        case ML_V_UNKNOWN_CMD: return "no such command";
        case ML_V_NO_CLOCK:    return "no clock yet, send just the word "
                                      "for a code";
        case ML_V_FUTURE:      return "your clock is ahead, send just the "
                                      "word for a code";
        case ML_V_BAD_CODE:    return "wrong or old code, send the word "
                                      "for a new code";
        default:               return ml_verdict_word(v);
    }
}

bool ml_reply_text(ml_verdict_t v, bool reply_refusals, const ml_cmd_t *c,
                   char *buf, size_t cap)
{
    if (v == ML_V_CHALLENGE)
    {
        /* exactly the answer to send back: WORD [args] CODE (2026-12-10) */
        snprintf(buf, cap, "%s%s%s %06u", c->cmd, c->args[0] ? " " : "", c->args,
                 (unsigned)c->code);
        return true;
    }
    if (v == ML_V_LOCK_NOTICE)
    {
        snprintf(buf, cap, "too many wrong codes: codes are locked for %u "
                 "min, wait and then send the command word again", (unsigned)c->code);
        return true;
    }
    /* stale / replay / before_boot are what a rebroadcast of a captured
     * genuine packet produces: answering would let anyone make the car
     * transmit on demand (re-review 2026-12-09) */
    if (!reply_refusals || v == ML_V_STALE || v == ML_V_REPLAY ||
        v == ML_V_BEFORE_BOOT || v == ML_V_CHAL_LIMIT ||
        v == ML_V_LOCKED)
    {
        return false;
    }
    snprintf(buf, cap, "%s refused: %s", c->cmd[0] ? c->cmd : "?",
             reason_plain(v));
    return true;
}

void ml_node_str(uint32_t node, char *buf, size_t cap)
{
    snprintf(buf, cap, "!%08x", (unsigned)node);
}

bool ml_parse_node(const char *s, uint32_t *out)
{
    if (s == NULL || *s == '\0')
    {
        return false;
    }

    uint64_t v = 0;

    if (s[0] == '!')
    {
        size_t n = strlen(s + 1);
        if (n == 0 || n > 8)
        {
            return false;
        }
        for (const char *p = s + 1; *p; p++)
        {
            if (!isxdigit((unsigned char)*p))
            {
                return false;
            }
            v = (v << 4) | (uint64_t)(isdigit((unsigned char)*p)
                                      ? *p - '0'
                                      : (tolower((unsigned char)*p) - 'a' + 10));
        }
    }
    else
    {
        if (strlen(s) > 10)
        {
            return false;
        }
        for (const char *p = s; *p; p++)
        {
            if (!isdigit((unsigned char)*p))
            {
                return false;
            }
            v = v * 10 + (uint64_t)(*p - '0');
        }
        if (v > 0xFFFFFFFFull)
        {
            return false;
        }
    }

    /* 0 and broadcast are not senders or destinations of a DM */
    if (v == 0 || v == ML_NODE_BCAST)
    {
        return false;
    }
    *out = (uint32_t)v;
    return true;
}

static int hexval(char c)
{
    if (c >= '0' && c <= '9')
    {
        return c - '0';
    }
    c = (char)tolower((unsigned char)c);
    if (c >= 'a' && c <= 'f')
    {
        return c - 'a' + 10;
    }
    return -1;
}

static int b64val(char c)
{
    if (c >= 'A' && c <= 'Z')
    {
        return c - 'A';
    }
    if (c >= 'a' && c <= 'z')
    {
        return c - 'a' + 26;
    }
    if (c >= '0' && c <= '9')
    {
        return c - '0' + 52;
    }
    if (c == '+' || c == '-')
    {
        return 62;
    }
    if (c == '/' || c == '_')
    {
        return 63;
    }
    return -1;
}

/* the Meshtastic app's form: 32 bytes in base64 are 43 characters and one
   '=' (or none); 2026-12-26 */
static bool parse_key_b64(const char *s, size_t n, uint8_t out[32])
{
    if (n == 44 && s[43] == '=')
    {
        n = 43;
    }
    if (n != 43)
    {
        return false;
    }
    uint32_t acc = 0;
    int bits = 0;
    int o = 0;
    for (size_t i = 0; i < n; i++)
    {
        int v = b64val(s[i]);
        if (v < 0)
        {
            return false;
        }
        acc = (acc << 6) | (uint32_t)v;
        bits += 6;
        if (bits >= 8)
        {
            bits -= 8;
            out[o++] = (uint8_t)(acc >> bits);
        }
    }
    /* 43 x 6 = 258 bits: the last 2 must be zero (one canonical spelling) */
    return o == 32 && (acc & ((1u << bits) - 1)) == 0;
}

bool ml_parse_key(const char *key, uint8_t out[32])
{
    if (key == NULL)
    {
        return false;
    }
    while (*key == ' ')                 /* pasted text often brings spaces */
    {
        key++;
    }
    size_t n = strlen(key);
    while (n > 0 && key[n - 1] == ' ')
    {
        n--;
    }
    if (n != 64)
    {
        return parse_key_b64(key, n, out);
    }
    for (int i = 0; i < 32; i++)
    {
        int hi = hexval(key[2 * i]);
        int lo = hexval(key[2 * i + 1]);
        if (hi < 0 || lo < 0)
        {
            return false;
        }
        out[i] = (uint8_t)((hi << 4) | lo);
    }
    return true;
}

/* is `word` (upper-case) an item of the comma list (any case, spaces ok)? */
static bool in_list(const char *list, const char *word)
{
    size_t wl = strlen(word);
    const char *p = list;

    while (p != NULL && *p)
    {
        while (*p == ' ' || *p == ',')
        {
            p++;
        }
        const char *e = p;
        while (*e && *e != ',')
        {
            e++;
        }
        const char *t = e;
        while (t > p && t[-1] == ' ')
        {
            t--;
        }
        if ((size_t)(t - p) == wl && wl > 0)
        {
            bool same = true;
            for (size_t i = 0; i < wl; i++)
            {
                if (toupper((unsigned char)p[i]) != word[i])
                {
                    same = false;
                    break;
                }
            }
            if (same)
            {
                return true;
            }
        }
        p = e;
    }
    return false;
}

static bool all_digits(const char *s, size_t n)
{
    if (n == 0)
    {
        return false;
    }
    for (size_t i = 0; i < n; i++)
    {
        if (!isdigit((unsigned char)s[i]))
        {
            return false;
        }
    }
    return true;
}

/* `WORD [args...] [epoch]` -> out->cmd / args / t. false = no usable word */
static bool parse_text(const uint8_t *txt, size_t len, ml_cmd_t *out)
{
    char buf[ML_TEXT_MAX + 1];
    const char *tok[24];
    size_t tl[24];
    int n = 0;

    /* a command whose meaning would change by cutting it is refused, never
     * run cut (review 2026-12-09): over 200 bytes, over 24 words, args over
     * 47 characters */
    if (txt == NULL || len > ML_TEXT_MAX)
    {
        return false;
    }
    /* trailing . , ! ? and spaces from a phone keyboard (2026-12-10); only
     * at the end, never inside */
    while (len > 0 && (isspace((unsigned char)txt[len - 1]) || txt[len - 1] == '.' ||
                       txt[len - 1] == ',' || txt[len - 1] == '!' ||
                       txt[len - 1] == '?'))
    {
        len--;
    }
    memcpy(buf, txt, len);
    buf[len] = '\0';

    for (size_t i = 0; i < len;)
    {
        while (i < len && isspace((unsigned char)buf[i]))
        {
            i++;
        }
        if (i >= len)
        {
            break;
        }
        if (n >= 24)
        {
            return false;
        }
        size_t s = i;
        while (i < len && !isspace((unsigned char)buf[i]))
        {
            i++;
        }
        tok[n] = buf + s;
        tl[n] = i - s;
        n++;
    }
    if (n == 0 || tl[0] >= ML_WORD_MAX)
    {
        return false;
    }
    for (size_t i = 0; i < tl[0]; i++)
    {
        char c = tok[0][i];
        if (!isalnum((unsigned char)c) && c != '_')
        {
            return false;
        }
        out->cmd[i] = (char)toupper((unsigned char)c);
    }
    out->cmd[tl[0]] = '\0';

    int last = n - 1;
    if (n > 1 && tl[last] >= ML_EPOCH_MIN_DIGITS && tl[last] <= 12 &&
        all_digits(tok[last], tl[last]))
    {
        int64_t t = 0;
        for (size_t i = 0; i < tl[last]; i++)
        {
            t = t * 10 + (tok[last][i] - '0');
        }
        out->t = t;
        last--;
    }

    size_t at = 0;
    for (int k = 1; k <= last; k++)
    {
        size_t need = tl[k] + (at ? 1 : 0);
        if (at + need >= sizeof(out->args))
        {
            return false;                    /* args beyond 47 chars */
        }
        if (at)
        {
            out->args[at++] = ' ';
        }
        memcpy(out->args + at, tok[k], tl[k]);
        at += tl[k];
    }
    out->args[at] = '\0';
    return true;
}

/* The last token of the args, when it is 1..8 digits, may be a code (an
 * epoch has 9+ digits and was taken before). `at` is where it starts. */
static bool code_token(const ml_cmd_t *c, size_t *at, size_t *len)
{
    size_t n = strlen(c->args);
    size_t k = n;

    while (k > 0 && c->args[k - 1] != ' ')
    {
        k--;
    }
    *at = k;
    *len = n - k;
    return *len <= 8 && all_digits(c->args + k, *len);
}

static void seen_add(ml_auth_state_t *st, const ml_packet_t *pkt)
{
    st->seen[st->seen_next].from = pkt->from;
    st->seen[st->seen_next].id = pkt->id;
    st->seen_next = (uint8_t)((st->seen_next + 1) % ML_SEEN_MAX);
}

/* Is the last token an answer (2026-12-10)? Exactly 6 digits: always (a
 * wrong one counts toward the lockout). Another 1..8 digits: an answer only
 * when a code is pending for this word, with args, and the args before the
 * token are the pending code's args (a typo, not counted); otherwise (other
 * args, or a pending code without args) the owner changed their mind: a new
 * request, the token stays an arg. */
static bool is_answer(const ml_chal_t *ch, const ml_cmd_t *c, int64_t now_us,
                      size_t at, size_t len)
{
    const char *pa = ml_chal_pending_args(ch, c->cmd, now_us);
    size_t head = (at > 0) ? at - 1 : 0;

    if (len == ML_CHAL_DIGITS)
    {
        return true;
    }
    /* a code pending with no args: START then START 10 is a new request */
    return pa != NULL && pa[0] != '\0' && strlen(pa) == head &&
           memcmp(pa, c->args, head) == 0;
}

/* the one lockout notice (or silence) for a locked sender */
static ml_verdict_t locked_verdict(ml_chal_t *ch, int64_t now_us, ml_cmd_t *out)
{
    out->code = ml_chal_lock_minutes(ch, now_us);
    return ml_chal_lock_notice(ch, now_us) ? ML_V_LOCK_NOTICE : ML_V_LOCKED;
}

/* a DM that is only 6 digits (2026-12-10): the code alone, matched against
 * the sender's live slots. The reply word of a refusal is "CODE". */
static bool is_bare_code(const ml_cmd_t *c)
{
    return c->args[0] == '\0' && c->t == 0 && strlen(c->cmd) == ML_CHAL_DIGITS &&
           all_digits(c->cmd, ML_CHAL_DIGITS);
}

static ml_verdict_t bare_path(ml_auth_state_t *st, const ml_packet_t *pkt,
                              int64_t now_us, ml_cmd_t *out)
{
    ml_chal_t *ch = &st->chal[out->sender];
    uint32_t value = 0;
    ml_chal_res_t r;

    for (int i = 0; i < ML_CHAL_DIGITS; i++)
    {
        value = value * 10 + (uint32_t)(out->cmd[i] - '0');
    }
    seen_add(st, pkt);
    if (ml_chal_locked(ch, now_us))
    {
        snprintf(out->cmd, sizeof(out->cmd), "CODE");
        return locked_verdict(ch, now_us, out);
    }
    r = ml_chal_answer_bare(ch, value, out->cmd, out->args, now_us);
    if (r == ML_CH_OK)
    {
        return ML_V_ACCEPT;
    }
    snprintf(out->cmd, sizeof(out->cmd), "CODE");
    return (r == ML_CH_SILENT) ? ML_V_CHAL_LIMIT : ML_V_BAD_CODE;
}

/* a timed word without an epoch (2026-12-10): ask for a code, or answer
 * one. No wall clock needed: the expiry runs on the monotonic now_us. A
 * locked sender gets one notice per lockout; anything inside the 20 s
 * reply gap gets silence. */
static ml_verdict_t challenge_path(ml_auth_state_t *st, const ml_packet_t *pkt,
                                   int64_t now_us, ml_rng_fn rng, ml_cmd_t *out)
{
    ml_chal_t *ch = &st->chal[out->sender];
    size_t at = 0;
    size_t len = 0;
    ml_chal_res_t r;
    ml_verdict_t v = ML_V_CHALLENGE;

    seen_add(st, pkt);
    if (ml_chal_locked(ch, now_us))
    {
        return locked_verdict(ch, now_us, out);
    }
    if (code_token(out, &at, &len) && is_answer(ch, out, now_us, at, len))
    {
        uint32_t value = 0;

        for (size_t i = 0; i < len; i++)
        {
            value = value * 10 + (uint32_t)(out->args[at + i] - '0');
        }
        out->args[at > 0 ? at - 1 : 0] = '\0';
        r = ml_chal_answer(ch, out->cmd, out->args, value, (int)len, now_us);
        v = (r == ML_CH_OK) ? ML_V_ACCEPT : ML_V_BAD_CODE;
    }
    else
    {
        r = ml_chal_request(ch, out->cmd, out->args, now_us, rng, &out->code);
    }
    return (r == ML_CH_SILENT) ? ML_V_CHAL_LIMIT : v;
}

static bool seen_has(const ml_auth_state_t *st, uint32_t from, uint32_t id)
{
    for (int i = 0; i < ML_SEEN_MAX; i++)
    {
        if (st->seen[i].from == from && st->seen[i].id == id && id != 0)
        {
            return true;
        }
    }
    return false;
}

static ml_verdict_t auth_inner(const ml_auth_cfg_t *cfg, ml_auth_state_t *st,
                               const ml_packet_t *pkt, uint32_t my_node,
                               int64_t now, bool clock_valid, int64_t now_us,
                               ml_rng_fn rng, ml_cmd_t *out)
{
    memset(out, 0, sizeof(*out));
    out->sender = -1;

    if (pkt == NULL || !pkt->decoded || pkt->portnum != ML_PORT_TEXT ||
        my_node == 0 || pkt->to != my_node || pkt->from == my_node)
    {
        return ML_V_IGNORE;
    }

    for (int i = 0; i < cfg->n_allow; i++)
    {
        if (cfg->allow[i].node == pkt->from)
        {
            out->sender = i;
            break;
        }
    }
    if (out->sender < 0)
    {
        return ML_V_STRANGER;
    }

    const ml_sender_t *s = &cfg->allow[out->sender];

    if ((cfg->require_pki || s->key_set) && !pkt->pki)
    {
        return ML_V_NOT_PKI;
    }
    if (s->key_set && (pkt->pubkey_len != 32 ||
                       memcmp(pkt->pubkey, s->key, 32) != 0))
    {
        return ML_V_KEY;
    }

    /* the seen ring first (2026-12-10): a repeat of a packet we answered
     * or ran is a replay, whatever it says */
    if (seen_has(st, pkt->from, pkt->id))
    {
        return ML_V_REPLAY;
    }
    if (!parse_text(pkt->payload, pkt->payload_len, out))
    {
        return ML_V_FORMAT;
    }

    if (is_bare_code(out))
    {
        return bare_path(st, pkt, now_us, out);
    }

    bool open = in_list(cfg->open_cmds, out->cmd);

    if (!open && cfg->commands[0] != '\0' && !in_list(cfg->commands, out->cmd))
    {
        return ML_V_UNKNOWN_CMD;
    }
    /* one open command per sender per 10 s, whatever the word */
    if (open && !ml_chal_open_run_ok(&st->chal[out->sender], now_us))
    {
        seen_add(st, pkt);
        return ML_V_CHAL_LIMIT;
    }

    if (!open)
    {
        int64_t w = (int64_t)cfg->window_s;

        if (out->t == 0)
        {
            return challenge_path(st, pkt, now_us, rng, out);
        }
        if (!clock_valid)
        {
            return ML_V_NO_CLOCK;
        }
        if (out->t < now - w)
        {
            return ML_V_STALE;
        }
        if (out->t > now + w)
        {
            return ML_V_FUTURE;
        }
        if (st->boot_epoch != 0 && out->t < st->boot_epoch)
        {
            return ML_V_BEFORE_BOOT;
        }
        /* strictly newer than the sender's last: an equal time is a replay
         * even after its id left the seen ring (one timed command per
         * second per sender; review 2026-12-09) */
        if (out->t <= st->last_t[out->sender])
        {
            return ML_V_REPLAY;
        }
        st->last_t[out->sender] = out->t;
        ml_chal_reset(&st->chal[out->sender]);   /* 2026-12-10 */
    }

    seen_add(st, pkt);
    return ML_V_ACCEPT;
}

/* Every reply to an allowed sender shares one 20 s gap (2026-12-10): a
 * refusal that would be answered is silent beyond it, and its packet is
 * remembered so that an immediate repeat is a replay. */
ml_verdict_t ml_auth_check(const ml_auth_cfg_t *cfg, ml_auth_state_t *st,
                           const ml_packet_t *pkt, uint32_t my_node,
                           int64_t now, bool clock_valid, int64_t now_us,
                           ml_rng_fn rng, ml_cmd_t *out)
{
    ml_verdict_t v = auth_inner(cfg, st, pkt, my_node, now, clock_valid, now_us,
                                rng, out);

    if (v == ML_V_FORMAT || v == ML_V_UNKNOWN_CMD || v == ML_V_NO_CLOCK ||
        v == ML_V_FUTURE)
    {
        seen_add(st, pkt);
        if (!ml_chal_take_gap(&st->chal[out->sender], now_us))
        {
            v = ML_V_CHAL_LIMIT;
        }
    }
    return v;
}
