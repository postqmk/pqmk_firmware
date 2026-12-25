// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#if defined(QMK_MCU_SH68F90) && defined(LOW_POWER_ENABLE)
#    include "sh68f90/power.h"
#endif
#define ARRAY_SIZE(array) (sizeof(array) / sizeof((array)[0]))

// An unused report_joystick_t must still have a member in standard C.
#ifndef JOYSTICK_ENABLE
#    define JOYSTICK_BUTTON_COUNT 1
#endif

#ifdef __SDCC
// SDCC emits vectors in the translation unit containing main().
#    ifdef SH68F90_PWM_MATRIX
void sh68f90_pwm_irq(void) __interrupt(8);
#    endif
// Keep weak declarations visible until all translation units are available.
#    define __attribute__(args) PQMK_ATTRIBUTE args
#    define PQMK_ATTRIBUTE(attr) PQMK_ATTR_##attr
#    ifdef PQMK_NATIVE_SDCC
#        define PQMK_ATTR_weak __weak
#    else
#        define PQMK_ATTR_weak PQMK_WEAK
#    endif
#    define PQMK_ATTR___packed__
#    define PQMK_ATTR_aligned(n)
#    define PQMK_ATTR_unused
#    define PQMK_ATTR_nonnull
#    define PQMK_ATTR_noinline

// SDCC emits lib8tion's inline beat helpers even when no effect uses them.
#    ifdef RGB_MATRIX_ENABLE
#        define get_millisecond_timer timer_read32
#    endif
#endif

// A per-pass snapshot in XRAM costs most of the timer reads it saves.
#if defined(SCAN_TIME_ENABLE) && defined(__MCC51__) && !defined(SCAN_TIME_STORAGE)
#    define SCAN_TIME_STORAGE __data
#endif

// SH68F90 USB and radio drivers use fixed callback tables. Keep the active
// driver pointer writable while reading the tables directly from flash.
#if defined(QMK_MCU_SH68F90) && !defined(HOST_DRIVER_STORAGE)
#    define HOST_DRIVER_STORAGE const __code
#endif
