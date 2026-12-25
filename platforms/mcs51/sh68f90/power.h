// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include <stdbool.h>

bool sh68f90_usb_active(void);
void sh68f90_usb_standby(bool wake);
void sh68f90_usb_resume(void);

// SDCC builds the vector table in the translation unit containing main.
void sh68f90_timer_wake(void) __interrupt(0) __naked;
void sh68f90_matrix_wake(void) __interrupt(1) __naked;
void sh68f90_usb_wake(void) __interrupt(7) __naked;
