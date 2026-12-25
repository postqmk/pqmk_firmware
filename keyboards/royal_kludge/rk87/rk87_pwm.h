// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "matrix.h"

#include "sh68f90/pwm_matrix.h"

extern bool rk87_battery_held;
#ifdef RK87_CHARGE_STATUS
bool rk87_status_active(bool usb);
#endif

// True while the interrupt owns the drives.
bool rk87_pwm_task(void);
void rk87_pwm_set_indicator_active(bool active);
