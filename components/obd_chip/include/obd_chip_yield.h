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
 * @file obd_chip_yield.h
 * @brief A monitor that gives way (2026-12-15): the claim AutoPID's park
 *        holds on the chip while it listens on a second bus. Part of
 *        obd_chip's public API (obd_chip.h includes it).
 *
 * A MONITOR claim fails a COMMAND claim at once ("busy (monitor)"): the
 * chip is streaming, and what asks for it is told so. That is right for a
 * monitor that has something to do, and wrong for the park, which holds the
 * chip only because nothing else wants it: the UDS Tool without
 * "Exclusive", J2534 in legacy mode and the console's chip commands were
 * refused for as long as the chip stood parked. A monitor the holder marks
 * (obd_chip_claim_monitor_yielding) is different in one thing: a COMMAND claim waits
 * for it, counted by obd_chip_waiters(), and the holder ends the monitor
 * when it sees that count. Every other MONITOR claim fails a COMMAND at
 * once, as before.
 *
 * After the monitor's release the chip is kept for the holder until it
 * says its restore is done (obd_chip_monitor_restored: the CAN formatting
 * back), so the waiting command does not find the chip as the monitor left
 * it. The keep ends by itself after OBD_YIELD_RESTORE_MAX_MS.
 */
#pragma once

#include <stdbool.h>

#include "esp_err.h"
#include "freertos/FreeRTOS.h"

#ifdef __cplusplus
extern "C" {
#endif

/** The longest the chip is kept for the holder of a yielding monitor after
 *  its release (fail-open, like the transaction's maximum hold). */
#define OBD_YIELD_RESTORE_MAX_MS 3000

/** Claim MONITOR as obd_chip_claim() does, and mark it as one that gives way
 *  to a COMMAND claim in the same step under the claim lock: no command can
 *  meet it taken and unmarked. The mark ends with the release. */
esp_err_t obd_chip_claim_monitor_yielding(TickType_t timeout);

/** True when the keep of the calling task (after its yielding monitor's
 *  release) has run out: a waiting claim took the chip, so what is left of
 *  the restore must not follow as commands between that claim's requests
 *  (2026-12-15). */
bool obd_chip_restore_lapsed(void);

/** The calling task holds a transaction (obd_chip_txn_begin): turn it into
 *  a MONITOR claim in one step, marked as one that gives way when @p yields.
 *  No other claim can come between the two (2026-12-15). Release as any
 *  monitor. ESP_ERR_INVALID_STATE without a transaction. */
esp_err_t obd_chip_txn_to_monitor(bool yields);

/** The holder of a yielding monitor has restored the chip after its
 *  release: the claims kept waiting meanwhile may take it. Harmless when
 *  nothing is kept. */
void obd_chip_monitor_restored(void);

/** True while a COMMAND claim is held (not a monitor, not an update): the
 *  poller does not park the chip behind one. */
bool obd_chip_command_held(void);

#ifdef __cplusplus
}
#endif
