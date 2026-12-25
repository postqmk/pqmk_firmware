// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// RK87 update 2149, packet writer at 0x8501. CS is P4.4.
#define RK87_CS_BIT 0xb4
#define RK87_CS_CR P4CR
#define RK87_CS_MASK 0x10
#define BK3632_CS_DELAY 10
#define BK3632_ACK_ATTEMPTS 60
#define BK3632_ACK_DELAY 30

// 2149 samples P5.6 twice before selecting the saved Bluetooth slot
// (high) or dongle (low). P7.5 senses the cable and P7.7 the charger.
#define RK87_SPARE_DRIVES
#define RK87_RADIO_SWITCH
#define LOW_POWER_MAX_WAKE_PINS 3
#define SH68F90_USB_WAKE_PIN 0x75
#define RK87_CHARGE_STATUS
