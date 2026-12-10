// Copyright 2026 QMK
// SPDX-License-Identifier: GPL-2.0-or-later

#pragma once

#include <stdbool.h>
#include <stdint.h>

// Pins only exist as identifiers in tests; the same type as the encoder tests' mock.
typedef uint8_t pin_t;

#ifndef gpio_read_pin
// Tests that read pins provide this.
bool gpio_read_pin(pin_t pin);
#endif
