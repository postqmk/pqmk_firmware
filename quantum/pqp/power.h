// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

#include "connection.h"

// POWER uses one byte per field. Never invent a percentage or infer charge
// completion from VBUS. Return PQP_POWER_UNKNOWN for unavailable readings.
enum {
    PQP_CHARGE_DISCONNECTED = 0,
    PQP_CHARGE_CHARGING     = 1,
    PQP_CHARGE_FULL         = 2,
    PQP_POWER_UNKNOWN       = 255,
};

// Defaults to the last valid battery sample, or unknown until one arrives.
uint8_t pqp_battery_percent(void);
uint8_t pqp_charge_state(void);

// Called at request, physical confirmation and deferred handoff. Check the
// selector and whether pairing is supported without changing any state.
bool pqp_host_allowed_kb(connection_host_t host, bool pair);

// The selected profile and driver are active. Perform any board-specific
// housekeeping and start pairing only when explicitly requested.
void pqp_host_selected_kb(connection_host_t host, bool pair);
