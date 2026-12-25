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

// Radio GPIO shares ports with the matrix. Use individual bit operations.
#define BK3632_CUSTOM_PINS
#define BK3632_NAME_EECONFIG

#define EEPROM_SIZE 128
#define BK3632_BT_ACK_MS 10
// Both stock firmwares let the connected dongle time out on its own.
#define BK3632_SKIP_IDLE_ON_DONGLE_STOP

// Allow the previous switch drive to settle, as on revision 2101.
#define RK87_DESELECT_DELAY 2

// Cache the radio's ten-step gauge. Standby uses the board's switch and
// cable inputs in addition to the matrix. Timings are in milliseconds.
#define BATTERY_SAMPLE_INTERVAL 1000
#define LOW_POWER_SLEEP_TIMEOUT 60000
#define LOW_POWER_STOP_TIMEOUT 300000
#define RK87_LOW_BATTERY_PERCENT 20
#define LOW_POWER_INHIBIT_ON_USB
#define LOW_POWER_KEEP_AWAKE_WHILE_HELD
#define LOW_POWER_LOW_BATTERY_TIMEOUT 30000
#define LOW_POWER_LOW_BATTERY_PERCENT RK87_LOW_BATTERY_PERCENT
#define LOW_POWER_IDLE_ON_SLEEP
