// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once

// Sink87G revision 2101, packet writer at 0x720b. CS is P7.5.
// P4.4 is an input on this board.
#define RK87_CS_BIT 0xfd
#define RK87_CS_CR P7CR
#define RK87_CS_MASK 0x20
#define BK3632_CS_DELAY 53
#define BK3632_ACK_ATTEMPTS 100
#define BK3632_ACK_DELAY 20
#define RK87_GPIO_INDICATORS
#define LOW_POWER_MAX_WAKE_PINS 2
#define SH68F90_USB_WAKE_PIN 0x44
