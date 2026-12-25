// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
// SDCC uses internal RAM for automatic variables and has less stack headroom.
#ifdef __SDCC
#    define NO_ACTION_TAPPING
#    define NO_ACTION_ONESHOT
#else
#    define ACTION_ONESHOT_NONREENTRANT
#endif
#define LAYER_STATE_8BIT

#define EEPROM_SIZE 128

// Allow the previous switch drive to settle, as on revision 2101.
#define RK87_DESELECT_DELAY 2
