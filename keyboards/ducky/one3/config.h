// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define USB_ENDPOINTS_ARE_REORDERABLE
#define GPIO_INPUT_PIN_DELAY 12
#define MATRIX_UNSELECT_DRIVE_HIGH

// Short VM slices let the matrix scan between chunks of a SuperLumi frame.
#ifndef SUPERLUMI_SLICE_OPS
#    define SUPERLUMI_SLICE_OPS 256
#endif

#if defined(NKRO_ENABLE) && !defined(__ASSEMBLER__)
#    include "ducky_dip.h"
#    define NKRO_DEFAULT_ON (!(ducky_dips() & 2u))
#endif

#ifdef CONFIRMATION_ENABLE
#    define CONFIRMATION_ASYNC_FLUSH
#endif

#define RGB_MATRIX_INDICATORS_WHEN_DISABLED
#define RGB_MATRIX_DEFAULT_MODE RGB_MATRIX_SOLID_COLOR

#define WEAR_LEVELING_BACKING_SIZE (8 * WEAR_LEVELING_LOGICAL_SIZE)
#define BACKING_STORE_WRITE_SIZE 4
