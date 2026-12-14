// Copyright 2026 Ingmar Steen (@iksteen)
// SPDX-License-Identifier: GPL-2.0-or-later

// Host stand-in for quantum/matrix.h: the key state, set with the harness's down and up commands

#pragma once

#include <stdbool.h>
#include <stdint.h>

#if (MATRIX_COLS <= 8)
typedef uint8_t matrix_row_t;
#elif (MATRIX_COLS <= 16)
typedef uint16_t matrix_row_t;
#else
typedef uint32_t matrix_row_t;
#endif

matrix_row_t matrix_get_row(uint8_t row);
