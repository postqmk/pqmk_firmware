// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Host stand-in for QMK's timer.h: the harness sets the time.

#pragma once

#include <stdint.h>

extern uint32_t harness_now;

static inline uint16_t timer_read(void) {
    return (uint16_t)harness_now;
}

static inline uint16_t timer_elapsed(uint16_t last) {
    return (uint16_t)((uint16_t)harness_now - last);
}

static inline uint32_t timer_read32(void) {
    return harness_now;
}

static inline uint32_t timer_elapsed32(uint32_t last) {
    return harness_now - last;
}
