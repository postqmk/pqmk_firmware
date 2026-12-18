// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "hal.h"
#include "gpio.h"

#if !NUC126_PAL_USE_PIN_DATA
#    error "Masked LED port requires individual pin writes"
#endif

static inline void output(pin_t pin, bool high) {
    palWriteLine(pin, high);
    palSetLineMode(pin, PAL_MODE_OUTPUT_PUSHPULL);
}
