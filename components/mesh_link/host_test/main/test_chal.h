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
 * @file test_chal.h
 * @brief Shared helpers of the challenge-code host tests (test_chal*.c).
 */
#pragma once

#include <stdbool.h>
#include <stdint.h>

#include "mesh_link_auth.h"

#define ME      0x2c3d4e5fu
#define USER    0x1a2b3c9cu
#define HA      0x3e4f5038u
#define NOW     1796871730LL
#define SEC     1000000LL

extern ml_auth_cfg_t s_cfg;
extern ml_auth_state_t s_st;
extern ml_packet_t s_pkt;
extern ml_cmd_t s_cmd;
extern char s_text[];
extern uint32_t s_next_rand;
extern uint32_t s_seq[40];
extern int s_seq_n;
extern int s_seq_i;
extern const uint8_t KEY_J[32];
extern const uint8_t KEY_X[32];

void chal_setup(void);
void make_dm(uint32_t from, const uint8_t *key, const char *text);
ml_verdict_t run_pkt(bool clock_ok, int64_t at_us);
ml_verdict_t send_dm(uint32_t from, const uint8_t *key, const char *text,
                     int64_t at_us);
ml_verdict_t user(const char *text, int64_t at_us);
bool is_locked(ml_verdict_t v);
