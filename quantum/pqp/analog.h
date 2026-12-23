// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdint.h>
#include <stdbool.h>

// Board provider. Indices are row-major matrix offsets. Travel and thresholds
// are in micrometres. A zero rapid trigger distance disables rapid trigger.
uint16_t pqp_travel(void);
uint16_t pqp_sample(uint16_t index);
bool     pqp_thresholds(uint16_t index, uint16_t actuation, uint16_t rapid);
bool     pqp_calibrate(void);
