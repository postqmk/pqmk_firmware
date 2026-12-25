// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "rk87_tables.h"

// 24 MHz / 32 / 167 / (17 drives + one blank) = 249.5 Hz.
// Leave 53 us for sampling and at least 41 us before the next interrupt.
#define SH68F90_PWM_PERIOD 167
#define SH68F90_PWM_START 40
#define SH68F90_PWM_WIDTH 96
#define SH68F90_PWM_DRIVE 0 // Full source drive, as on stock revision 2101.
#define SH68F90_PWM_PIXELS RK87_PIXELS

_Static_assert(MATRIX_ROWS == 17 && MATRIX_COLS == 6, "Unexpected RK87 matrix");
