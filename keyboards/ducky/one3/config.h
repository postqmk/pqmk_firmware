// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#define USB_ENDPOINTS_ARE_REORDERABLE
#define GPIO_INPUT_PIN_DELAY 12
#define MATRIX_UNSELECT_DRIVE_HIGH

#if defined(NKRO_ENABLE) && !defined(__ASSEMBLER__)
#    include "ducky_dip.h"
#    define NKRO_DEFAULT_ON (!(ducky_dips() & 2u))
#endif
