// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>
#include <stdint.h>

// The scanner supplies these functions. They must be safe in the PWM ISR.
void matrix_window_deselect(void);
void matrix_window_select(uint8_t row);
void matrix_scan_window(void);

// Called before each matrix scan. True while the interrupt owns the drives.
bool sh68f90_pwm_task(bool enabled);
void sh68f90_pwm_stop(void);

// Physical GRB triple, including dedicated indicators outside the key layout.
void sh68f90_pwm_set_pixel(uint8_t slot, uint8_t r, uint8_t g, uint8_t b);
